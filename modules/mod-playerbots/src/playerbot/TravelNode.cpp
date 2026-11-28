// botpch.h supplied the boost headers; the module build has no precompiled
// header, so the one use here names its own.
#include <boost/filesystem.hpp>

#include "TravelNode.h"
#include "WaterPathProgress.h" // GHOST_WATER_PATH_PROGRESS_20261120
#include "RouteOrderJoin.h"    // ROUTE_ORDER_JOIN_20261121
#include "strategy/values/DeadValues.h"
#include <queue>
#include "TravelRoutePolicy.h"
#include "GossipTaxiRoutes.h" // GOBLIN_GOSSIP_TAXI_20261022
#include "TravelGraphFallback.h" // TRAVEL_GRAPH_FALLBACK_M1_20261025
#include "Maps/UcRouteDiag.h"
#include "NoRouteFix.h" // NO_ROUTE_FIX_20261027
#include "playerbot/LavaRingFixBot.h" // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_NO_ROUTE_SNAP
#include "TravelNavBuilder.h" // TRAVEL_GRAPH_REPAIR_20261031 (G1)
#include "TeleportPathCut.h"  // HEARTHSTONE_ROUTE_CUT_FIX_20261119
#include "TravelDockSnap.h"   // TRAVEL_GRAPH_REPAIR_20261031 (G2)
#include "RouteSafety.h"      // TRAVEL_GRAPH_REPAIR_20261031 (R1-R5)
#include "TravelGraphConnect.h" // TRAVEL_GRAPH_CONNECT_20261101 (G2d)
#include "DeeprunPortalStart.h" // PORTAL_ZONE_START_20261127
#include "Group/Group.h"      // TRAVEL_GRAPH_REPAIR_20261031 (R4)
#include "playerbot/TravelMgr.h"

#include <cmath>
#include <cstdio> // TRAVEL_GRAPH_FALLBACK_M1_20261025: snprintf
#include <iomanip>
#include <regex>
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_set>

#include "ObjectMgr.h"
#include "PlayerbotAI.h"
#include "LocalPullSafetyWiring.h"
#include "strategy/values/PossibleTargetsValue.h"
#include "Maps/MoveMapSharedDefines.h"
#include "Maps/PathFinder.h"
#include "Transports/Transport.h"
#include "strategy/values/BudgetValues.h"
#include "strategy/values/LastMovementValue.h"
#include "playerbot/ServerFacade.h"
#include "Maps/MoveMap.h"
#include "strategy/values/HazardsValue.h"

using namespace ai;
using namespace MaNGOS;

// Penqle's Singleton<> requires an explicit instantiation in a .cpp file.
INSTANTIATE_SINGLETON_1(ai::TravelNodeMap);

//TravelNodePath(float distance = 0.1f, float extraCost = 0, TravelNodePathType pathType = TravelNodePathType::walk, uint64 pathObject = 0, bool calculated = false, std::vector<uint8> maxLevelCreature = { 0,0,0 }, float swimDistance = 0)
std::string TravelNodePath::print()
{
    std::ostringstream out;
    out << std::fixed << std::setprecision(1);
    out << distance << "f,";
    out << extraCost << "f,";
    out << std::to_string(uint8(pathType)) << ",";
    out << pathObject << ",";
    out << (calculated ? "true" : "false") << ",";
    out << std::to_string(maxLevelCreature[0]) << "," << std::to_string(maxLevelCreature[1]) << "," << std::to_string(maxLevelCreature[2]) << ",";
    out << swimDistance << "f";

    return out.str().c_str();
}

//Gets the extra information needed to properly calculate the cost.
void TravelNodePath::calculateCost(bool distanceOnly)
{
    std::unordered_map<FactionTemplateEntry const*, bool> aReact, hReact;

    bool aFriend, hFriend;

    if (calculated)
        return;

    try
    {

        distance = 0.1f;
        maxLevelCreature = { 0,0,0 };
        swimDistance = 0;

        WorldPosition lastPoint = WorldPosition();
        for (auto& point : path)
        {
            if (!distanceOnly)
                for (auto& creaturePair : point.getCreaturesNear(50)) //Agro radius + 5
                {
                    CreatureData const cData = creaturePair->second;
                    CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(cData.creature_id[0]);

                    if (cInfo)
                    {
                        FactionTemplateEntry const* factionEntry = sFactionTemplateStore.LookupEntry(cInfo->Faction);

                        if (aReact.find(factionEntry) == aReact.end())
                            aReact.insert(std::make_pair(factionEntry, PlayerbotAI::friendToAlliance(factionEntry)));
                        aFriend = aReact.find(factionEntry)->second;

                        if (hReact.find(factionEntry) == hReact.end())
                            hReact.insert(std::make_pair(factionEntry, PlayerbotAI::friendToHorde(factionEntry)));
                        hFriend = hReact.find(factionEntry)->second;

                        if (maxLevelCreature[0] < cInfo->MaxLevel && !aFriend && !hFriend)
                            maxLevelCreature[0] = cInfo->MaxLevel;
                        if (maxLevelCreature[1] < cInfo->MaxLevel && aFriend && !hFriend)
                            maxLevelCreature[1] = cInfo->MaxLevel;
                        if (maxLevelCreature[2] < cInfo->MaxLevel && !aFriend && hFriend)
                            maxLevelCreature[2] = cInfo->MaxLevel;
                    }
                }

            if (lastPoint && point.getMapId() == lastPoint.getMapId())
            {
                if (!distanceOnly && ((point.isVmapLoaded() && point.isInWater()) ||
                    (lastPoint.isVmapLoaded() && lastPoint.isInWater())))
                    swimDistance += point.distance(lastPoint);

                distance += point.distance(lastPoint);
            }

            lastPoint = point;
        }

        if (!distanceOnly)
            calculated = true;
    }
    catch (...)
    {
    }
}

// Refresh only the geometric fields that are derived from persisted path
// points. The hostile-creature annotations remain intact. Reading terrain
// directly avoids loading every MMAP tile as a side effect of this startup
// normalization.
bool TravelNodePath::recalculateGeometry()
{
    float refreshedDistance = 0.1f;
    float refreshedSwimDistance = 0.0f;
    WorldPosition lastPoint;

    for (WorldPosition const& point : path)
    {
        if (lastPoint && point.getMapId() == lastPoint.getMapId())
        {
            float const segmentDistance = point.distance(lastPoint);
            if (std::isfinite(segmentDistance) && segmentDistance >= 0.0f)
            {
                TerrainInfo const* terrain = sTerrainMgr.LoadTerrain(point.getMapId());
                bool const pointInWater = terrain &&
                    terrain->IsInWater(point.getX(), point.getY(), point.getZ());
                bool const lastPointInWater = terrain &&
                    terrain->IsInWater(lastPoint.getX(), lastPoint.getY(), lastPoint.getZ());

                refreshedDistance += segmentDistance;
                if (pointInWater || lastPointInWater)
                    refreshedSwimDistance += segmentDistance;
            }
        }

        lastPoint = point;
    }

    refreshedSwimDistance = std::min(refreshedSwimDistance, refreshedDistance);
    bool const changed = std::fabs(distance - refreshedDistance) > 0.1f ||
        std::fabs(swimDistance - refreshedSwimDistance) > 0.1f;
    distance = refreshedDistance;
    swimDistance = refreshedSwimDistance;
    return changed;
}

//The cost to travel this path. 
// ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A4: graph planning uses native
// path/price data, known endpoints and the faction's mount availability.
static bool RouteTaxiFare(uint32 pathId, uint8 teamView, TaxiMask const& known, uint32& fare)
{
    TaxiPathEntry const* path = sTaxiPathStore.LookupEntry(pathId);
    if (!path)
        return false;
    TaxiNodesEntry const* from = sTaxiNodesStore.LookupEntry(path->from);
    TaxiNodesEntry const* to = sTaxiNodesStore.LookupEntry(path->to);
    uint32 const faction = teamView == route_safety::TEAM_ALLIANCE_VIEW ? 1 : 0;
    if (!from || !to || !from->MountCreatureID[faction] || !to->MountCreatureID[faction])
        return false;
    if (!gossip_taxi::Find(pathId) &&
        (!route_safety::KnowsTaxiNode(known, path->from) || !route_safety::KnowsTaxiNode(known, path->to)))
        return false;
    uint32 nativePath = 0;
    sObjectMgr.GetTaxiPath(path->from, path->to, nativePath, fare);
    return nativePath == pathId;
}

float TravelNodePath::getCost(Unit* unit, uint32 cGold)
{
    float modifier = 1.0f; //Global modifier
    float timeCost = 0.1f;
    float runDistance = distance - swimDistance;
    float speed = 8.0f; //default run speed
    float swimSpeed = 4.0f; //default swim speed.

    Player* bot = dynamic_cast<Player*>(unit);
    if (bot)
    {
        if (path.size() && path.back().getMapId() == 530 && bot->GetLevel() < 58) //Outland
            return -1;

        if (path.size() && path.back().getMapId() == 571 && bot->GetLevel() < 68) //Northrend
            return -1;

        //Check if we can use this area trigger.
        if (getPathType() == TravelNodePathType::areaTrigger && pathObject)
        {
            uint32 triggerId = getPathObject();
            AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(pathObject);
            AreaTrigger const* at = sObjectMgr.GetAreaTrigger(pathObject);
            if (atEntry && at && atEntry->mapid == bot->GetMapId())
            {
                Map* map = WorldPosition(atEntry->mapid, atEntry->box_x, atEntry->box_y, atEntry->box_z).getMap(bot->GetInstanceId());
                if (map)
                    if (at && at->conditionId && !sObjectMgr.IsConditionSatisfied(at->conditionId, bot, map, nullptr, (ConditionSource)CONDITION_FROM_AREATRIGGER_TELEPORT))
                        return -1;
            }
        }

        if (getPathType() == TravelNodePathType::staticPortal && pathObject)
        {
            uint32 goEntry = getPathObject();

            auto data = sGOStorage.LookupEntry<GameObjectInfo>(goEntry);

            if (!data)
                return -1;

            FactionTemplateEntry const* factionEntry = sFactionTemplateStore.LookupEntry(data->faction);

            if(factionEntry)
                if (PlayerbotAI::GetFactionReaction(factionEntry, bot->GetFactionTemplateEntry()) < REP_NEUTRAL)
                    return -1;
        }

        if (getPathType() == TravelNodePathType::flightPath && pathObject)
        {
            if (!bot->IsAlive())
                return -1;

            TaxiPathEntry const* taxiPath = sTaxiPathStore.LookupEntry(pathObject);

            if (taxiPath)
            {
                if (ai::GenericBotFixApplies(bot))
                {
                    uint32 fare = 0;
                    uint8 const view = bot->GetTeam() == ALLIANCE ? route_safety::TEAM_ALLIANCE_VIEW : route_safety::TEAM_HORDE_VIEW;
                    if (!RouteTaxiFare(pathObject, view, bot->m_taxi.GetKnownTaxiMask(), fare) || fare > cGold)
                        return -1;
                }
                else
                {
                    if (gossip_taxi::Find(pathObject) || (!bot->isTaxiCheater() &&
                        (taxiPath->price > cGold || !bot->m_taxi.IsTaximaskNodeKnown(taxiPath->to))))
                        return -1;
                    auto const* from = sTaxiNodesStore.LookupEntry(taxiPath->from);
                    auto const* to = sTaxiNodesStore.LookupEntry(taxiPath->to);
                    uint32 const faction = bot->GetTeam() == ALLIANCE ? 1 : 0;
                    if (!from || !to || !from->MountCreatureID[faction] || !to->MountCreatureID[faction])
                        return -1;
                }
            }
            else
            {
                if (!PlayerbotAI::CanSpellClick(bot, pathObject)) //Click Spell flightpath.
                    return -1;
            }
        }

        speed = bot->GetSpeed(MOVE_RUN);
        swimSpeed = bot->GetSpeed(MOVE_SWIM);

        if (bot->HasSpell(1066))
            swimSpeed *= 1.5;

        uint32 level = bot->GetLevel();
        bool isAlliance = PlayerbotAI::friendToAlliance(bot->GetFactionTemplateEntry());

        int factionAnnoyance = 0;

        if (maxLevelCreature.size() > 0)
        {
            int mobAnnoyance = (maxLevelCreature[0] - level) - 10; //Mobs 10 levels below do not bother us.

            if (isAlliance)
                factionAnnoyance = (maxLevelCreature[2] - level) - 10;              //Opposite faction below 10 do not bother us.
            else if (!isAlliance)
                factionAnnoyance = (maxLevelCreature[1] - level) - 10;

            if (mobAnnoyance > 0)
                modifier += 0.1 * mobAnnoyance;     //For each level the whole path takes 10% longer.
            if (factionAnnoyance > 0)
                modifier += 0.3 * factionAnnoyance; //For each level the whole path takes 30% longer.
        }
    }
    else if (getPathType() == TravelNodePathType::flightPath)
        return -1;


    if (getPathType() != TravelNodePathType::walk)
        timeCost = extraCost * modifier;
    else
        timeCost = GetWalkTravelTime(runDistance, swimDistance, speed, swimSpeed) * modifier;

    return timeCost;
}

uint32 TravelNodePath::getPrice()
{
    if (getPathType() != TravelNodePathType::flightPath)
        return 0;

    if (!pathObject)
        return 0;

    TaxiPathEntry const* taxiPath = sTaxiPathStore.LookupEntry(pathObject);

    if (!taxiPath)
        return 0;

    uint32 path = 0, fare = 0;
    sObjectMgr.GetTaxiPath(taxiPath->from, taxiPath->to, path, fare);
    return path == pathObject ? fare : taxiPath->price;
}


uint32 TravelNode::getAreaTriggerId()
{
    for (auto link : *getLinks())
    {
        if (link.second->getPathType() != TravelNodePathType::areaTrigger)
            continue;

        AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(link.second->getPathObject());
        if (!atEntry)
            continue;

        WorldPosition inPos = WorldPosition(atEntry->mapid, atEntry->x, atEntry->y, atEntry->z - 4.0f, 0);

        if (*getPosition() == inPos)
            return link.second->getPathObject();
    }

    return 0;
}

bool TravelNode::isAreaTriggerTarget(uint32 areaTriggerId)
{
    for (uint32 i = 0; i < sAreaTriggerStore.GetNumRows(); i++)
    {
        if (areaTriggerId && areaTriggerId != i)
            continue;

        AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(i);
        if (!atEntry)
            continue;

        AreaTrigger const* at = sObjectMgr.GetAreaTrigger(i);
        if (!at)
            continue;

        WorldPosition outPos = WorldPosition(at->target_mapId, at->target_X, at->target_Y, at->target_Z, at->target_Orientation);

        if (*getPosition() == outPos)
            return true;
    }

    return false;
}

//Creates or appends the path from one node to another. Returns if the path.
// ---- TRAVEL_GRAPH_REPAIR_20261031 (G1) -------------------------------------
// MMapManager::loadAllMapTiles / IsMMapIsLoaded are stubs in this core (no-op /
// always true), so TravelNodeMap::LoadMaps loads nothing and an offline graph
// build sees only the tiles some player happened to load. Load the tiles of
// the box around the two points (plus one tile margin) explicitly; loadMap is
// idempotent, the set only spares repeated fopen() of missing tiles.
static void loadNavTilesFor(uint32 mapId, float x0, float y0, float x1, float y1)
{
    static std::mutex triedLock;
    static std::unordered_set<uint64> tried;

    float const grid = 533.33333f;
    int const ax = int(32.0f - std::max(y0, y1) / grid) - 1, bx = int(32.0f - std::min(y0, y1) / grid) + 1;
    int const ay = int(32.0f - std::max(x0, x1) / grid) - 1, by = int(32.0f - std::min(x0, x1) / grid) + 1;
    for (int tx = std::max(0, ax); tx <= std::min(63, bx); ++tx)
        for (int ty = std::max(0, ay); ty <= std::min(63, by); ++ty)
        {
            uint64 const key = (uint64(mapId) << 16) | (uint64(tx) << 8) | uint64(ty);
            {
                std::lock_guard<std::mutex> guard(triedLock);
                if (!tried.insert(key).second)
                    continue;
            }
            MMAP::MMapFactory::createOrGetMMapManager()->loadMap(mapId, tx, ty);
        }
}

static_assert(int(TravelNav::TN_NAV_GROUND) == int(NAV_GROUND) && int(TravelNav::TN_NAV_WATER) == int(NAV_WATER) &&
    int(TravelNav::TN_NAV_STEEP) == int(NAV_STEEP_SLOPES) && int(TravelNav::TN_NAV_MAGMA) == int(NAV_MAGMA) && int(TravelNav::TN_NAV_SLIME) == int(NAV_SLIME),
    "TravelNavBuilder.h flags must match MoveMapSharedDefines.h");

// Walk path for the travel graph without a unit. Complete paths end exactly on
// the end node (buildPath's isPathTo test); a failed build returns the partial
// points so buildPath records an incomplete path, as before.
std::vector<WorldPosition> TravelNode::navGraphPath(WorldPosition const& startPos, WorldPosition const& endPos)
{
    if (startPos.getMapId() != endPos.getMapId())
        return { startPos };

    loadNavTilesFor(startPos.getMapId(), startPos.getX(), startPos.getY(), endPos.getX(), endPos.getY());

    dtNavMeshQuery const* query = MMAP::MMapFactory::createOrGetMMapManager()->GetNavMeshQuery(startPos.getMapId());
    TravelNav::Result result = TravelNav::Build(query,
        TravelNav::Pt{ startPos.getX(), startPos.getY(), startPos.getZ() },
        TravelNav::Pt{ endPos.getX(), endPos.getY(), endPos.getZ() });

    std::vector<WorldPosition> out;
    if (!result.complete)
    {
        out.push_back(startPos);
        return out;
    }

    // Movement follows these points one MoveTo at a time: keep them close
    // (as the core's smooth path does) and on the mesh.
    std::vector<TravelNav::Pt> const dense = TravelNav::DensifyOnMesh(query, result.points, 8.0f);
    out.reserve(dense.size());
    for (TravelNav::Pt const& p : dense)
        out.push_back(WorldPosition(startPos.getMapId(), p.x, p.y, p.z, 0.0f));
    out.back() = endPos;
    return out;
}

TravelNodePath* TravelNode::buildPath(TravelNode* endNode, Unit* bot, bool postProcess)
{
    if (getMapId() != endNode->getMapId())
        return nullptr;

    TravelNodePath* returnNodePath;

    returnNodePath = getPathTo(endNode);                    

    if (returnNodePath->getComplete())                      
        return returnNodePath;

    std::vector<WorldPosition> path = returnNodePath->getPath();

    WorldPosition startPos = *getPosition();     
    WorldPosition endPos = *endNode->getPosition();

    if (path.empty())
        path = { startPos };                      

    // TRAVEL_GRAPH_REPAIR_20261031 (G1): the core PathFinder has no unit-less
    // mode (PathInfo::calculate returns NOPATH without a source unit), so every
    // graph path built without a bot failed. During the startup generation /
    // repair the walk path is built on the navmesh directly (TravelNavBuilder.h).
    if (!bot && sTravelNodeMap.isNavGraphBuild())
        path = navGraphPath(startPos, endPos);
    else
        path = endPos.getPathFromPath(path, bot);     
    bool canPath = endPos.isPathTo(path);         

    //Cheat a little for walk -> portal/transport.
    if (!canPath && !isTransport() && !getAreaTriggerId() && (endNode->getAreaTriggerId() || endNode->isTransport()))
    {
        if (endPos.isPathTo(path, 20.0f))
        {
            if(path.back().distance(endPos) > 1.0f)
                path.push_back((endPos+path.back())*0.5f);
            path.push_back(endPos);
            canPath = true;
        }
    }

    if (canPath && path.size() == 2 && this->getDistance(endNode) > 5.0f) //Very small path probably bad pathfinder or flying. Stop using it.
        canPath = false;

    if (canPath && path.size() > 2) //Do not allow the path to slope too much at the end (pathfinder cheating)
    {
        WorldPosition firstPos = path.front();
        WorldPosition secondPos = path[1];

        float vDist = fabs(firstPos.getZ() - secondPos.getZ());
        float hDist = firstPos.fDist(secondPos);

        if (vDist > 10 && (hDist == 0 || vDist / hDist > 2))
            canPath = false;
        else
        {
            WorldPosition firstPos = path.back();
            WorldPosition secondPos = path[path.size() - 2];

            float vDist = fabs(firstPos.getZ() - secondPos.getZ());
            float hDist = firstPos.fDist(secondPos);

            if (vDist > 10 && (hDist == 0 || vDist / hDist > 2))
                canPath = false;
        }
    }

    returnNodePath->setPath(path);
    returnNodePath->setComplete(canPath);

    TravelNodePath* backNodePath; //Get/Build the reverse path.

    if (!endNode->hasPathTo(this))
        backNodePath = endNode->buildPath(this, bot, postProcess);
    else
        backNodePath = endNode->getPathTo(this);

    if (!canPath)
    {
        std::vector<WorldPosition> backPath = backNodePath->getPath();

        if (backPath.size())
        {
            if (backNodePath->getComplete()) //Reverse works so use that.
            {
                //MANGOS_ASSERT(startPos.isPathTo(backPath));
                std::reverse(backPath.begin(), backPath.end());
                path = backPath;
                canPath = backNodePath->getComplete();
            }
            else  if (path.back().distance(backPath.back()) < 5.0f) //Both paths are nearly touching. Make a jump.
            {
                std::reverse(backPath.begin(), backPath.end());
                path.insert(path.end(), backPath.begin(), backPath.end());
                canPath = true;
            }
        }
    }
   
    returnNodePath->setPath(path);
    returnNodePath->setComplete(canPath);

    if (canPath && !hasLinkTo(endNode))
        setLinkTo(endNode);

    if (!returnNodePath->getCalculated())
    {
        returnNodePath->calculateCost(!postProcess);
    }

    return returnNodePath;
}


// TRAVEL_GRAPH_CONNECT_20261101 (G2d): buildPath's first-direction test on its own. buildPath falls back to
// the reversed path of the other direction (a drop becomes a climb); the repair pass uses this to keep
// only the directions the navmesh really supports. Same tests as buildPath, no side effects.
bool TravelNode::canWalkDirect(TravelNode* endNode)
{
    if (getMapId() != endNode->getMapId())
        return false;

    WorldPosition startPos = *getPosition();
    WorldPosition endPos = *endNode->getPosition();
    std::vector<WorldPosition> path = navGraphPath(startPos, endPos);
    bool canPath = endPos.isPathTo(path);

    if (!canPath && !isTransport() && !getAreaTriggerId() && (endNode->getAreaTriggerId() || endNode->isTransport()))
    {
        if (endPos.isPathTo(path, 20.0f))
        {
            if (path.back().distance(endPos) > 1.0f)
                path.push_back((endPos + path.back()) * 0.5f);
            path.push_back(endPos);
            canPath = true;
        }
    }

    if (canPath && path.size() == 2 && this->getDistance(endNode) > 5.0f)
        canPath = false;

    if (canPath && path.size() > 2)
    {
        auto steep = [](WorldPosition const& a, WorldPosition const& b)
        {
            float const vDist = fabs(a.getZ() - b.getZ());
            float const hDist = a.fDist(b);
            return vDist > 10 && (hDist == 0 || vDist / hDist > 2);
        };
        if (steep(path.front(), path[1]) || steep(path.back(), path[path.size() - 2]))
            canPath = false;
    }

    return canPath;
}

//Generic routine to remove references to nodes. 
void TravelNode::removeLinkTo(TravelNode* node, bool removePaths) {

    if (node) //Unlink this specific node
    {
        if (removePaths)
            paths.erase(node);

        links.erase(node);
        routes.erase(node);
    }
    else { //Remove all references to this node.        
        for (auto& node : sTravelNodeMap.getNodes())
        {
            if (node->hasPathTo(this))
                node->removeLinkTo(this, removePaths);
        }
        links.clear();
        paths.clear();
        routes.clear();
    }
}

std::vector<TravelNode*> TravelNode::getNodeMap(bool importantOnly, std::vector<TravelNode*> ignoreNodes, bool mapOnly)
{
    std::vector<TravelNode*> openList;
    std::vector<TravelNode*> closeList;

    openList.push_back(this);

    uint32 i = 0;

    while (i < openList.size())
    {
        TravelNode* currentNode = openList[i];

        i++;

        if (!importantOnly || currentNode->isImportant())
            closeList.push_back(currentNode);

        for (auto& nextPath : *currentNode->getLinks())
        {
            TravelNode* nextNode = nextPath.first;

            if (mapOnly && nextNode->getMapId() != getMapId())
                continue;

            if (std::find(openList.begin(), openList.end(), nextNode) != openList.end())
                continue;

            if (!ignoreNodes.empty() && std::find(ignoreNodes.begin(), ignoreNodes.end(), nextNode) != ignoreNodes.end())
                continue;

            openList.push_back(nextNode);
        }
    }

    return closeList;
}

bool TravelNode::isUselessLink(TravelNode* farNode)
{
    if (getPathTo(farNode)->getPathType() != TravelNodePathType::walk)
        return false;

    float farLength;
    TravelNodePath* farPath = nullptr;
    if (hasLinkTo(farNode))
    {
        farPath = getPathTo(farNode);
        farLength = farPath->getDistance();

        if (uint32 areaTriggerId = getAreaTriggerId()) //If area triggers are linked to a nearby exit remove all other links.
        {
            bool farIsTarget = farNode->isAreaTriggerTarget();

            for (auto& link : *getLinks())
            {
                TravelNode* nearNode = link.first;

                if (farNode == nearNode)
                    continue;

                if (farNode->getMapId() != nearNode->getMapId())
                    continue;

                WorldPosition nearPos = *nearNode->getPosition();
                float nearLength = link.second->getDistance();

                if (!farIsTarget && nearNode->isAreaTriggerTarget() && nearLength < 20.0f)
                    return true;
            }
        }
    }
    else
        farLength = getDistance(farNode);

    for (auto& link : *getLinks())
    {
        TravelNode* nearNode = link.first;
        WorldPosition nearPos = *nearNode->getPosition();
        float nearLength = link.second->getDistance();

        if (farNode == nearNode)
            continue;

        if (farNode->hasLinkTo(this) && !nearNode->hasLinkTo(this))
            continue;

        if (nearNode->getAreaTriggerId()) //This node might get removed later, can not use it as a faster route.
            continue;

        if (nearNode->hasLinkTo(farNode))
        {
            //Is it quicker to go past second node to reach first node instead of going directly?
            if (nearLength + nearNode->linkDistanceTo(farNode) < farLength * 1.1)
                return true;

            //Does the path come across the nearby node.
            if (farPath)
                if (nearPos.closestSq(farPath->getPath()).distance(nearPos) < INTERACTION_DISTANCE)
                    return true;
        }
        else
        {
            if (!nearNode->hasRouteTo(farNode, true))
                continue;

            if (nearNode->getAreaTriggerId()) //This node might get removed later, can not use it as a faster route.
                continue;

            TravelNodeRoute route = sTravelNodeMap.getRoute(nearNode, farNode, nullptr);

            if (route.isEmpty())
                continue;

            if (route.hasNode(this))
                continue;

            //Is it quicker to go past second (and multiple) nodes to reach the first node instead of going directly?
            if (nearLength + route.getTotalDistance() < farLength * 1.1)
                return true;
        }
    }

    return false;
}

bool TravelNode::cropUselessLinks()
{
    bool hasRemoved = false;

    for (auto& firstLink : *getPaths())
    {
        TravelNode* farNode = firstLink.first;
        if (this->hasLinkTo(farNode) && this->isUselessLink(farNode))
        {
            this->removeLinkTo(farNode, false);
            farNode->removeLinkTo(this, false);
            hasRemoved = true;

            if (sPlayerbotAIConfig.hasLog("crop.csv"))
            {
                std::ostringstream out;
                out << getName() << ",";
                out << farNode->getName() << ",";
                WorldPosition().printWKT({ *getPosition(),*farNode->getPosition() },out,1);
                out << std::fixed;

                sPlayerbotAIConfig.log("crop.csv", out.str().c_str());
            }
        }
        if (farNode->hasLinkTo(this) && farNode->isUselessLink(this))
        {
            farNode->removeLinkTo(this, false);
            this->removeLinkTo(farNode, false);
            hasRemoved = true;

            if (sPlayerbotAIConfig.hasLog("crop.csv"))
            {
                std::ostringstream out;
                out << getName() << ",";
                out << farNode->getName() << ",";
                WorldPosition().printWKT({ *getPosition(),*farNode->getPosition() }, out,1);
                out << std::fixed;

                sPlayerbotAIConfig.log("crop.csv", out.str().c_str());
            }
        }
    }

    return hasRemoved;

    /*

    //vector<std::pair<TravelNode*, TravelNode*>> toRemove;
    for (auto& firstLink : getLinks())
    {


        TravelNode* firstNode = firstLink.first;
        float firstLength = firstLink.second.getDistance();
        for (auto& secondLink : getLinks())
        {
            TravelNode* secondNode = secondLink.first;
            float secondLength = secondLink.second.getDistance();

            if (firstNode == secondNode)
                continue;

            if (std::find(toRemove.begin(), toRemove.end(), [firstNode, secondNode](std::pair<TravelNode*, TravelNode*> pair) {return pair.first == firstNode || pair.first == secondNode;}) != toRemove.end())
                continue;

            if (firstNode->hasLinkTo(secondNode))
            {
                //Is it quicker to go past first node to reach second node instead of going directly?
                if (firstLength + firstNode->linkLengthTo(secondNode) < secondLength * 1.1)
                {
                    if (secondNode->hasLinkTo(this) && !firstNode->hasLinkTo(this))
                        continue;

                    toRemove.push_back(make_pair(this, secondNode));
                }
            }
            else
            {
                TravelNodeRoute route = sTravelNodeMap.getRoute(firstNode, secondNode, false);

                if (route.isEmpty())
                    continue;

                if (route.hasNode(this))
                    continue;

                //Is it quicker to go past first (and multiple) nodes to reach the second node instead of going directly?
                if (firstLength + route.getLength() < secondLength * 1.1)
                {
                    if (secondNode->hasLinkTo(this) && !firstNode->hasLinkTo(this))
                        continue;

                    toRemove.push_back(make_pair(this, secondNode));
                }
            }
        }

        //Reverse cleanup. This is needed when we add a node in an existing map.
        if (firstNode->hasLinkTo(this))
        {
            firstLength = firstNode->getPathTo(this)->getDistance();

            for (auto& secondLink : firstNode->getLinks())
            {
                TravelNode* secondNode = secondLink.first;
                float secondLength = secondLink.second.getDistance();

                if (this == secondNode)
                    continue;

                if (std::find(toRemove.begin(), toRemove.end(), [firstNode, secondNode](std::pair<TravelNode*, TravelNode*> pair) {return pair.first == firstNode || pair.first == secondNode; }) != toRemove.end())
                    continue;

                if (firstNode->hasLinkTo(secondNode))
                {
                    //Is it quicker to go past first node to reach second node instead of going directly?
                    if (firstLength + firstNode->linkLengthTo(secondNode) < secondLength * 1.1)
                    {
                        if (secondNode->hasLinkTo(this) && !firstNode->hasLinkTo(this))
                            continue;

                        toRemove.push_back(make_pair(this, secondNode));
                    }
                }
                else
                {
                    TravelNodeRoute route = sTravelNodeMap.getRoute(firstNode, secondNode, false);

                    if (route.isEmpty())
                        continue;

                    if (route.hasNode(this))
                        continue;

                    //Is it quicker to go past first (and multiple) nodes to reach the second node instead of going directly?
                    if (firstLength + route.getLength() < secondLength * 1.1)
                    {
                        if (secondNode->hasLinkTo(this) && !firstNode->hasLinkTo(this))
                            continue;

                        toRemove.push_back(make_pair(this, secondNode));
                    }
                }
            }
        }

    }

    for (auto& nodePair : toRemove)
        nodePair.first->unlinkNode(nodePair.second, false);
        */
}

bool TravelNode::isEqual(TravelNode* compareNode)
{
    if (!hasLinkTo(compareNode))
        return false;

    if (!compareNode->hasLinkTo(this))
        return false;

    for (auto& node : sTravelNodeMap.getNodes())
    {
        if (node == this || node == compareNode)
            continue;

        if (node->hasLinkTo(this) != node->hasLinkTo(compareNode))
            return false;

        if (hasLinkTo(node) != compareNode->hasLinkTo(node))
            return false;
    }

    return true;
}

void TravelNode::print(bool printFailed)
{
    WorldPosition* startPosition = getPosition();

    uint32 mapSize = getNodeMap(true).size();

    std::ostringstream out;
    std::string name = getName();
    name.erase(remove(name.begin(), name.end(), '\"'), name.end());
    out << name.c_str() << ",";
    out << std::fixed << std::setprecision(2);
    point.printWKT(out);
    out << getZ() << ",";
    out << getO() << ",";
    out << (isImportant() ? 1 : 0) << ",";
    out << mapSize;

    sPlayerbotAIConfig.log("travelNodes.csv", out.str().c_str());

    std::vector<WorldPosition> ppath;

    for (auto& endNode : sTravelNodeMap.getNodes())
    {
        if (endNode == this)
            continue;

        if (!hasPathTo(endNode))
            continue;

        TravelNodePath* path = getPathTo(endNode);

        if (!hasLinkTo(endNode) && urand(0, 20) && !printFailed)
            continue;

        ppath = path->getPath();

        if (ppath.size() < 2 && hasLinkTo(endNode))
        {
            ppath.push_back(point);
            ppath.push_back(*endNode->getPosition());
        }

        if (ppath.size() > 1)
        {
            std::ostringstream out;

            uint32 pathType = 1;
            if (!hasLinkTo(endNode) && !path->getComplete())
                pathType = 0;
            else if (path->getPathType() == TravelNodePathType::transport)
                pathType = 2;
            else if (path->getPathType() == TravelNodePathType::areaTrigger && getMapId() == endNode->getMapId())
                pathType = 3;
            else if (path->getPathType() == TravelNodePathType::areaTrigger)
                pathType = 4;
            else if (path->getPathType() == TravelNodePathType::flightPath)
                pathType = 5;
            else if (!hasLinkTo(endNode))
                pathType = 6;
            else if (path->getPathType() == TravelNodePathType::staticPortal)
                pathType = 7;

            out << pathType << ",";
            out << std::fixed << std::setprecision(2);
            point.printWKT(ppath, out, 1);
            out << path->getPathObject() << ",";
            out << path->getDistance() << ",";
            out << path->getCost() << ",";
            out << (path->getComplete() ? 0 : 1) << ",";
            out << std::to_string(path->getMaxLevelCreature()[0])<< ",";
            out << std::to_string(path->getMaxLevelCreature()[1]) << ",";
            out << std::to_string(path->getMaxLevelCreature()[2]) << ",";

            name = getName();
            name.erase(remove(name.begin(), name.end(), '\"'), name.end());
            out << name.c_str() << ",";

            name = endNode->getName();
            name.erase(remove(name.begin(), name.end(), '\"'), name.end());
            out << name.c_str();

            sPlayerbotAIConfig.log("travelPaths.csv", out.str().c_str());
        }
    }
}

bool TravelPath::cutTo(PathNodePoint point, bool including)
{
    auto it = std::find(fullPath.begin(), fullPath.end(), point);

    if (it != fullPath.end())
    {
        auto cutIt = including ? std::next(it) : it;

        if (cutIt != fullPath.begin())
            if (std::prev(cutIt)->type == PathNodeType::NODE_FLIGHTPATH)
                MANGOS_ASSERT(cutIt->type != PathNodeType::NODE_FLIGHTPATH || cutIt->entry != std::prev(cutIt)->entry);
                

        fullPath.erase(fullPath.begin(), cutIt);
        return true;
    }
    
    return false;
}

//Attempts to move ahead of the path.
void TravelPath::makeShortCut(WorldPosition startPos, float maxDist, Unit* bot)
{
    if (getPath().empty() || (HasStartSnap() && fullPath.front().point.distance(startPos) <= 0.01f))
        return;

    float maxDistSq = maxDist * maxDist;
    float minDist = -1;
    float totalDist = fullPath.begin()->point.sqDistance(startPos);
    std::vector<PathNodePoint> newPath;
    WorldPosition firstNode;

    for (auto& p : fullPath) //cycle over the full path
    {
        //if (p.point.getMapId() != startPos.getMapId())
        //    continue;

        if (p.point.getMapId() == startPos.getMapId() && p.isWalkable())
        {
            float curDist = p.point.sqDistance(startPos);

            if (&p != &fullPath.front())
                totalDist += p.point.sqDistance(std::prev(&p)->point);

            if (curDist < sPlayerbotAIConfig.tooCloseDistance * sPlayerbotAIConfig.tooCloseDistance) //We are on the path. This is a good starting point
            {
                minDist = curDist;
                totalDist = curDist;
                newPath.clear();
            }

            if (p.type != PathNodeType::NODE_PREPATH) //Only look at the part after the first node and in the same map.
            {
                if (!firstNode)
                    firstNode = p.point;

                if (minDist == -1 || curDist < minDist || (curDist < maxDistSq && curDist < totalDist / 2)) //Start building from the last closest point or a point that is close but far on the path.
                {
                    minDist = curDist;
                    totalDist = curDist;
                    newPath.clear();
                }
            }
        }

        newPath.push_back(p);
    }

    if (newPath.empty() || minDist > maxDistSq || newPath.front().point.getMapId() != startPos.getMapId())
    {
        clear();
        return;
    }

    WorldPosition beginPos = newPath.begin()->point;

    //The old path seems to be the best.
    if (newPath.front() == fullPath.front() || beginPos.distance(firstNode) < sPlayerbotAIConfig.tooCloseDistance)
        return;

    //We are (nearly) on the new path. Just follow the rest.
    if (beginPos.distance(startPos) < sPlayerbotAIConfig.tooCloseDistance)
    {
        fullPath = newPath;
        return;
    }

    std::vector<WorldPosition> toPath = startPos.getPathTo(beginPos, bot);

    //We can not reach the new begin position. Follow the complete path.
    if (!beginPos.isPathTo(toPath))
        return;

    //Move to the new path and continue.
    fullPath.clear();
    addPath(toPath);
    addPath(newPath);

    return;
}

bool TravelPath::shouldMoveToNextPoint(WorldPosition startPos, std::vector<PathNodePoint>::iterator beg, std::vector<PathNodePoint>::iterator ed, std::vector<PathNodePoint>::iterator p, float& moveDist, float maxDist)
{
    if (p == ed) //We are the end. Stop now.
        return false;

    auto nextP = std::next(p);

    // Fix assertion fail due to nextP to be invalidate
    if (nextP == ed) //We are the end. Stop now.
        return false;

    //We are moving to a area trigger node and want to move to the next teleport node.
    if (p->type == PathNodeType::NODE_AREA_TRIGGER && nextP->type == PathNodeType::NODE_AREA_TRIGGER && p->entry == nextP->entry)
    {
        return false; //Move to teleport and activate area trigger.
    }

    //We are moving to a area trigger node and want to move to the next teleport node.
    if (p->type == PathNodeType::NODE_STATIC_PORTAL && nextP->type == PathNodeType::NODE_STATIC_PORTAL && p->entry == nextP->entry)
    {
        return false; //Move to teleport and activate area trigger.
    }

    //We are using a hearthstone.
    if (p->type == PathNodeType::NODE_TELEPORT && nextP->type == PathNodeType::NODE_TELEPORT && p->entry == nextP->entry)
    {
        return false; //Use the teleport
    }

    //We are almost at a transport node. Move to the node before this.   
    if (nextP->type == PathNodeType::NODE_TRANSPORT && nextP->entry)
    {
        return false;
    }
    
    //We are moving to a transport node.
    if (p->type == PathNodeType::NODE_TRANSPORT && p->entry)
    {
        if (nextP->type != PathNodeType::NODE_TRANSPORT && p != beg && std::prev(p)->type != PathNodeType::NODE_TRANSPORT) //We are not using the transport. Skip it.
            return true;

        return false; //Teleport to exit of transport.
    }

    //We are moving to a flightpath and want to fly.
    if (p->type == PathNodeType::NODE_FLIGHTPATH && nextP->type == PathNodeType::NODE_FLIGHTPATH)
    {
        return false;
    }

    float nextMove = p->point.distance(nextP->point);

    if (p->point.getMapId() != startPos.getMapId() || ((moveDist + nextMove > maxDist || startPos.distance(nextP->point) > maxDist) && moveDist > 0))
    {
        return false;
    }

    moveDist += nextMove;

    return true;
}

//Next position to move to
std::vector<PathNodePoint>::iterator TravelPath::getNextPoint(WorldPosition startPos, float maxDist, bool onTransport, Unit const* mover)
{
    auto startP = fullPath.begin();

    if (!onTransport)
    {
        // ROUTE_ORDER_JOIN_20261121: resume on the segment the bot is beside,
        // and off the route refuse a closer later vertex that skips a detour.
        // The 3D-nearest vertex on the far side of a ridge became the spline
        // target and the chord ran through the rock. Transport keeps the first
        // point. Water progress below still advances this index in order and
        // still does not query water on a dry route.
        route_order::Vec3 const botPos{ startPos.getX(), startPos.getY(), startPos.getZ() };
        auto const nodeAt = [&](std::size_t i) -> route_order::Node
        {
            PathNodePoint const& node = fullPath[i];
            return { { node.point.getX(), node.point.getY(), node.point.getZ() },
                node.isWalkable(), node.point.getMapId() == startPos.getMapId() };
        };
        int const join = route_order::SelectLandStart(fullPath.size(), nodeAt, botPos);
        if (join >= 0 && std::size_t(join) < fullPath.size())
            startP = fullPath.begin() + join;
    }

    if (startP == fullPath.end())
        return startP;

    // GHOST_WATER_PATH_PROGRESS_20261120: on a surface swim route (the bot is
    // in water and the destination is not under water, the same condition
    // under which MoveTo2 lifts underwater points to the surface) route points
    // below the swimmer are reached horizontally. Only consecutive walkable
    // points below the bot are concerned; special nodes, points above it and
    // routes to an underwater destination keep the 3D rules. The water state
    // is looked up only when one of these rules could change the result,
    // and only for a mover already known to be in water: a player's cached
    // environment flag, another unit's swim flag. Without a mover (special
    // movement look-ahead) the rules are off.
    int surfaceRoute = -1;
    auto surfaceSwimRoute = [&]()
    {
        if (surfaceRoute < 0)
        {
            WorldPosition const& dest = fullPath.back().point;
            bool const swimmer = mover && (mover->GetTypeId() == TYPEID_PLAYER ? mover->IsInWater() :
                mover->m_movementInfo.HasMovementFlag(MOVEFLAG_SWIMMING));
            surfaceRoute = swimmer && !onTransport && dest.getMapId() == startPos.getMapId() && !dest.isUnderWater() ? 1 : 0;
        }
        return surfaceRoute > 0;
    };
    auto below = [&](PathNodePoint const& p)
    {
        return p.isWalkable() && p.point.getMapId() == startPos.getMapId() && p.point.getZ() < startPos.getZ();
    };
    auto passedHorizontally = [&](std::vector<PathNodePoint>::iterator p)
    {
        auto const n = std::next(p);
        return n != fullPath.end() && below(*p) && below(*n) &&
            water_path::Project2D(startPos.getX(), startPos.getY(), p->point.getX(), p->point.getY(),
                n->point.getX(), n->point.getY()) >= 1.0f;
    };

    // Segments the swimmer already passed horizontally, in route order.
    if (!onTransport && passedHorizontally(startP) && surfaceSwimRoute())
        while (passedHorizontally(startP))
            ++startP;

    float moveDist = startP->point.distance(startPos);
    // Standing above startP counts as standing on it: the loop below then
    // advances to the next point, as on land.
    if (moveDist > 0.0f && below(*startP) &&
        water_path::StandsAbove(startP->point.getX() - startPos.getX(), startP->point.getY() - startPos.getY(),
            startP->point.getZ() - startPos.getZ()) && surfaceSwimRoute())
        moveDist = 0.0f;

    //Move as far as we are allowed
    for (auto p = startP; p != fullPath.end(); p++)
    {
        if (shouldMoveToNextPoint(startPos, fullPath.begin(), fullPath.end(), p, moveDist, maxDist))
            continue;

        startP = p;

        break;
    }

    if (startP == fullPath.end() || !startP->isWalkable())
        return startP;

    auto nextP = std::next(startP);

    if (nextP == fullPath.end())
        return startP;

    //If startPos is between startP and nextP we want to move to NextP instead.
    float project = startPos.projectOnSegment(startP->point, nextP->point);
    if (!(project > 0.0f && project < 1.0f) && below(*startP) && below(*nextP))
    {
        float const project2D = water_path::Project2D(startPos.getX(), startPos.getY(),
            startP->point.getX(), startP->point.getY(), nextP->point.getX(), nextP->point.getY());
        if (project2D > 0.0f && project2D < 1.0f && surfaceSwimRoute())
            project = project2D;
    }
    if (project > 0.0f && project < 1.0f)
        return nextP;

    return startP;
}

bool TravelPath::UpcommingSpecialMovement(WorldPosition startPos, float maxDist, bool onTransport)
{
    if (getPath().empty())
        return false;

    auto startP = getNextPoint(startPos, maxDist, onTransport);

    auto prevP = startP, nextP = startP;
    if (startP != fullPath.begin())
        prevP = std::prev(prevP);
    if (std::next(nextP) != fullPath.end())
        nextP = std::next(nextP);

    //We are moving towards a teleport. Move to portal an activate area trigger
    if (startP->type == PathNodeType::NODE_AREA_TRIGGER)
    {
        if (startP->entry) //For area triggers we need to be close enough to trigger it's activation.
        {
            AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(startP->entry);
            if (!atEntry)
                return false;

            AreaTrigger const* at = sObjectMgr.GetAreaTrigger(startP->entry);
            if (!at)
                return false;

            if(!IsPointInAreaTriggerZone(atEntry, startPos.getMapId(), startPos.getX(), startPos.getY(), startPos.getZ(), 0.5f))
                return false;
        }

        cutTo(*startP, false);

        return true;
    }

    //We are moving towards a static portal. Move to portal and use it.
    if (startP->type == PathNodeType::NODE_STATIC_PORTAL && startPos.distance(startP->point) < INTERACTION_DISTANCE)
    {
        cutTo(*startP, false);

        return true;
    }

    //We are using a hearthstone
    // HEARTHSTONE_ROUTE_CUT_FIX_20261119: when startP is the departure point
    // of the same teleport leg, keep it as the front so HandleSpecialMovement
    // sees front = departure, next = arrival and casts (TeleportPathCut.h).
    if (nextP->type == PathNodeType::NODE_TELEPORT)
    {
        bool const keepStart = teleport_path_cut::ForTeleport(startP->type == PathNodeType::NODE_TELEPORT,
            startP->entry, nextP->entry) == teleport_path_cut::Cut::Start;
        cutTo(keepStart ? *startP : *nextP, false);
        return true;
    }

    //We are moving towards a flight path. Move to flight master and activate flight path.
    if (startP->type == PathNodeType::NODE_FLIGHTPATH && startPos.distance(startP->point) < INTERACTION_DISTANCE)
    {
        cutTo(*startP, false);
        return true;
    }

    // If the next point is a transport, stop here and let HandleSpecialMovement /
    // UseTransport wait for the vehicle.  Without this guard ordinary movement can
    // continue into the transport stop position itself while the elevator/boat is
    // absent -- for elevators that means walking straight into the shaft.
    if (sPlayerbotAIConfig.transportTeleportType < 2 &&
        !onTransport &&
        nextP->type == PathNodeType::NODE_TRANSPORT)
    {
        cutTo(*startP, false);
        return true;
    }

    //Walk on / teleport to transport.
    if (sPlayerbotAIConfig.transportTeleportType < 2 && startP->type == PathNodeType::NODE_TRANSPORT)
    {
        uint32 entry = nextP->entry;

        if (!onTransport) 
        {
            cutTo(*prevP, false); //Previous point = dock, startP = where transport will stop.
            return true;
        }

        for (auto p = startP; p != fullPath.end(); p++) //Move along the transport path to the end of the boat ride.
        {
            if (p->type != PathNodeType::NODE_TRANSPORT || (p->entry && p->entry != entry))
            {
                cutTo(*p, false); //PrevP = where transport will stop, startP = dock where we want to walk to.
                return true;
            }

            prevP = p;
        }
    }
        
    // Teleport to end of transport. Boats and zeppelins are not cut to the
    // arrival stop while the bot is still ashore: UseTransport would then
    // wait for the ship at the far dock and never register a passenger.
    // The departure stop (first point of this vessel) is the dock. Elevators
    // and trams keep the arrival cut, and a bot already aboard does too.
    if (sPlayerbotAIConfig.transportTeleportType == 2 && nextP->type == PathNodeType::NODE_TRANSPORT)
    {
        uint32 vesselEntry = 0;
        auto const runStart = startP->type == PathNodeType::NODE_TRANSPORT ? startP : nextP;
        for (auto scan = runStart; scan != fullPath.end() && scan->type == PathNodeType::NODE_TRANSPORT; ++scan)
        {
            if (scan->entry)
            {
                vesselEntry = scan->entry;
                break;
            }
        }

        GameObjectInfo const* vesselInfo = vesselEntry ? sGOStorage.LookupEntry<GameObjectInfo>(vesselEntry) : nullptr;
        bool const moVessel = vesselInfo && vesselInfo->type == GAMEOBJECT_TYPE_MO_TRANSPORT;

        if (moVessel && !onTransport)
        {
            auto depart = runStart;
            for (auto p = runStart; p != fullPath.end() && p->type == PathNodeType::NODE_TRANSPORT; ++p)
            {
                if (p->entry == vesselEntry)
                {
                    depart = p;
                    break;
                }
            }

            // makeDockNode keeps the platform within 20 yd of this stop.
            // Farther than that, leave the route intact: ClipPath stops at
            // the first transport point and the bot walks to the dock.
            // Cutting to the vessel node now would board them from wherever
            // they stand, which is the teleport this path is not allowed to do.
            static constexpr float MO_BOARD_APPROACH_2D = 25.0f;
            if (startPos.getMapId() != depart->point.getMapId() ||
                startPos.sqDistance2d(depart->point) > MO_BOARD_APPROACH_2D * MO_BOARD_APPROACH_2D)
                return false;

            cutTo(*depart, false);
            return true;
        }

        for (auto p = startP + 1; p != fullPath.end(); p++) //Move along the transport path to the end of the boat ride.
        {
            if (p->type != PathNodeType::NODE_TRANSPORT)
            {
                cutTo(*prevP, false); //PrevP = where transport will stop, startP = dock where we want to walk to.
                return true;
            }

            prevP = p;
        }
    }    

    return false;
}

// UC_ELEVATOR_FIX_20261105: p is the boarding stop of a vertical elevator
// (GAMEOBJECT_TYPE_TRANSPORT whose leg goes straight up or down from here).
static bool IsVerticalElevatorStop(std::vector<PathNodePoint>::const_iterator p, std::vector<PathNodePoint>::const_iterator end)
{
    if (p == end || p->type != PathNodeType::NODE_TRANSPORT || !p->entry)
        return false;

    GameObjectInfo const* info = sGOStorage.LookupEntry<GameObjectInfo>(p->entry);
    if (!info || info->type != GAMEOBJECT_TYPE_TRANSPORT)
        return false;

    for (auto q = std::next(p); q != end && q->type == PathNodeType::NODE_TRANSPORT && q->entry == p->entry; ++q)
    {
        if (q->point.getMapId() == p->point.getMapId() &&
            q->point.sqDistance2d(p->point) < INTERACTION_DISTANCE * INTERACTION_DISTANCE &&
            std::fabs(q->point.getZ() - p->point.getZ()) >= INTERACTION_DISTANCE)
            return true;
    }

    return false;
}

// UC_ELEVATOR_FIX_20261105b: the ride for a transport link from 'from' to 'to'
// that has no stored points. The reverse link's stored ride is used, reversed,
// only when it starts at 'to' and ends at 'from' (within 5 yd each), so the
// direction and both stops are right (Undercity A/B: 1636->1637 reversed for
// 1637->1636; Deeprun tram cars). Otherwise (no reverse, a reverse that
// never leaves one stop such as the Mesa [A,A] links, or one that ends at a
// pause like Undercity C 1639->1638) the straight ride departure -> arrival.
// Different maps: empty result, the caller keeps the old handling.
static std::vector<WorldPosition> EmptyTransportLeg(TravelNode* from, TravelNode* to)
{
    WorldPosition const departure = *from->getPosition();
    WorldPosition const arrival = *to->getPosition();

    if (departure.getMapId() != arrival.getMapId())
        return {};

    float const stopSq = INTERACTION_DISTANCE * INTERACTION_DISTANCE;

    if (to->hasPathTo(from))
    {
        std::vector<WorldPosition> back = to->getPathTo(from)->getPath();
        if (back.size() >= 2 &&
            back.front().getMapId() == arrival.getMapId() && back.back().getMapId() == departure.getMapId() &&
            back.front().sqDistance(arrival) < stopSq && back.back().sqDistance(departure) < stopSq)
        {
            std::reverse(back.begin(), back.end());
            return back;
        }
    }

    return { departure, arrival };
}

void TravelPath::ClipPath(PlayerbotAI* ai, Unit* mover, bool ignoreEnemyTargets, bool localPullSafety)
{
    // Keep the off-mesh leg when the path still starts at the live position.
    // Clipping keeps the snap flag so dispatch checks the actual entry.
    auto startP = HasStartSnap() && fullPath.size() >= 2 && fullPath.front().point.distance(mover) <= 0.01f
        ? std::next(fullPath.begin()) : getNextPoint(mover, 0.0f, false, mover);
    if (startP == fullPath.end())
        return;

    cutTo(*startP, false);

    AiObjectContext* context = ai->GetAiObjectContext();
    std::list<ObjectGuid> targets;
    if (!ai->IsStateActive(BotState::BOT_STATE_COMBAT) && !ai->GetBot()->IsDead() && !ignoreEnemyTargets)
        targets = AI_VALUE_LAZY(std::list<ObjectGuid>, "possible attack targets");

    std::list<HazardPosition> hazards = AI_VALUE(std::list<HazardPosition>, "hazards");

    auto endP = fullPath.end();
    auto prevP = fullPath.begin();

    for (auto p = fullPath.begin(); p != fullPath.end(); p++)
    {
        for (auto& targetGuid : targets)
        {
            if (!targetGuid.IsCreature())
                continue;

            Unit* unit = ai->GetUnit(targetGuid);
            if (!unit || unit->IsDead())
                continue;

            if (unit->GetLevel() > mover->GetLevel() + 5)
                continue;

            float range = unit->GetAttackDistance(mover);
            if (WorldPosition(unit).sqDistance(p->point) > range * range)
                continue;

            if (!unit->CanAttackOnSight(mover) || !unit->IsWithinLOSInMap(mover))
                continue;

            endP = p;
            break;
        }

        if (endP != fullPath.end())
            break;

        for (const HazardPosition& hazard : hazards)
        {
            const WorldPosition& hazardPosition = hazard.first;
            const float hazardRange = hazard.second;
            const float distance = p->point.sqDistance(hazardPosition);
            if (distance <= hazardRange * hazardRange)
            {

                endP = p;
                break;
            }
        }

        if (endP != fullPath.end())
            break;

        if (p->point.sqDistance(fullPath.begin()->point) > sPlayerbotAIConfig.reactDistance * sPlayerbotAIConfig.reactDistance)
            endP = p;
        else if (!p->isWalkable())
        {
            endP = p;

            // UC_ELEVATOR_FIX_20261105: an elevator stop is the car's position
            // in its shaft, not ground. With the car away there is no floor
            // there: the navmesh resolves the point to another level (Undercity
            // lower stop -40.8 -> 55.3, the upper hall) and DROP_GUARD refuses
            // the whole leg every time (snap_drop, drop 96), so the bot never
            // gets near the lift. Walk to the platform point before the stop;
            // from there UpcommingSpecialMovement/UseTransport wait for the car.
            if (p != fullPath.begin() && prevP != p && prevP->isWalkable() &&
                prevP->point.getMapId() == p->point.getMapId() &&
                prevP->point.sqDistance2d(p->point) <= 20.0f * 20.0f &&
                IsVerticalElevatorStop(p, fullPath.end()))
                endP = prevP;
        }
        else
        {
            // ROUTE_CLIP_GAP_20261121. Swimmers keep the historical gap so a
            // vertical ascent stays its own leg. Land uses 125 yards, and a
            // newly included segment may not climb past the 52 degree limit.
            bool const swimmer = mover && (mover->GetTypeId() == TYPEID_PLAYER ? mover->IsInWater() :
                mover->m_movementInfo.HasMovementFlag(MOVEFLAG_SWIMMING));
            float const gapSq = p->point.sqDistance(prevP->point);
            if (route_order::ClipGapExceeds(gapSq, swimmer) ||
                route_order::LongClimbIsTooSteep(gapSq, p->point.sqDistance2d(prevP->point),
                    p->point.getZ() - prevP->point.getZ(), swimmer))
                endP = prevP;
        }


        if (endP != fullPath.end())
            break;



        prevP = p;
    }

    if (endP != fullPath.end())
        fullPath.erase(std::next(endP), fullPath.end());

    // LOCAL_PULL_SAFETY_20261123: retain native hazard/special-node clipping,
    // then inspect only the imminent, already generated walking prefix. No
    // path search, navmesh mutation or grid visitor. Reuse the target cache
    // used by grind/attackers; positions and native predicates are read live.
    if (!localPullSafety || ignoreEnemyTargets || mover != ai->GetBot() ||
        mover->GetTransport() || !local_pull::Applies(ai))
        return;
    auto* cached = context->HasValue("possible targets") ?
        dynamic_cast<PossibleTargetsValue*>(context->GetUntypedValue("possible targets")) : nullptr;
    auto const* nearby = cached ? cached->CachedTargets() : nullptr;
    // No observation is not a safe verdict. Preserve native routing until
    // the normal target producer has observed this neighborhood; do not
    // manufacture a world scan from movement or strand non-grinding bots.
    if (!nearby)
        return;
    local_pull::Assessment safety(ai, *nearby);
    if (safety.Empty())
        return;

    local_pull::Point from = local_pull::Position(mover);
    std::size_t segments = 0;
    for (std::size_t i = 0; i < fullPath.size(); ++i)
    {
        auto& point = fullPath[i];
        if (!point.isWalkable() || point.point.getMapId() != mover->GetMapId())
            break;
        local_pull::Point const to{point.point.getX(), point.point.getY(), point.point.getZ()};
        float const length = std::sqrt(local_pull::DistanceSq(from, to));
        if (length < 0.01f)
            continue;
        if (segments++ == local_pull::MaxSegments)
        {
            fullPath.erase(fullPath.begin() + i, fullPath.end());
            break; // unknown suffix is never dispatched as safe
        }
        float const fraction = safety.WalkFraction(from, to);
        if (fraction < 1.0f)
        {
            float const stop = std::max(0.0f, fraction - local_pull::Clearance / length);
            if (stop * length < local_pull::Clearance || (i == 0 && HasStartSnap()))
                fullPath.erase(fullPath.begin() + i, fullPath.end());
            else
            {
                point.point = WorldPosition(mover->GetMapId(), from.x + (to.x-from.x)*stop,
                    from.y + (to.y-from.y)*stop, from.z + (to.z-from.z)*stop);
                fullPath.erase(fullPath.begin() + i + 1, fullPath.end());
            }
            break;
        }
        from = to;
    }
}

std::ostringstream TravelPath::print()
{
    std::ostringstream out;

    out << sPlayerbotAIConfig.GetTimestampStr();
    out << "+00," << "1,";
    out << std::fixed;

    WorldPosition().printWKT(getPointPath(), out, 1);

    return out;
}

float TravelNodeRoute::getTotalDistance()
{
    float totalLength = 0;
    for (uint32 i = 0; i < nodes.size() - 2; i++)
    {
        totalLength += nodes[i]->linkDistanceTo(nodes[i + 1]);
    }

    return totalLength;
}

TravelPath TravelNodeRoute::buildPath(std::vector<WorldPosition> pathToStart, std::vector<WorldPosition> pathToEnd, Unit* bot)
{
    TravelPath travelPath;

    Unit* botForPath = bot;

    if (!pathToStart.empty()) //From start position to start of path.
    {
        travelPath.addPath(pathToStart, PathNodeType::NODE_PREPATH);
    }

    TravelNode* prevNode = nullptr;
    for (auto& node : nodes)
    {
        if (prevNode)
        {
            TravelNodePath* nodePath = nullptr;
            if (prevNode->hasPathTo(node))  //Get the path to the next node if it exists.
                nodePath = prevNode->getPathTo(node);

            if (!nodePath || !nodePath->getComplete()) //Build the path to the next node if it doesn't exist.
            {
                if (!prevNode->isTransport())
                    nodePath = prevNode->buildPath(node, botForPath);
                else //For transports we have no proper path since the node is in air/water. Instead we build a reverse path and follow that.
                {
                    node->buildPath(prevNode, botForPath); //Reverse build to get proper path.
                    nodePath = prevNode->getPathTo(node);
                }
            }

            TravelNodePath returnNodePath;

            if (!nodePath || !nodePath->getComplete()) //It looks like we can't properly path to our node. Make a temporary reverse path and see if that works instead.
            {
                returnNodePath = *node->buildPath(prevNode, botForPath); //Build reverse path and save it to a temporary variable.
                std::vector<WorldPosition> path = returnNodePath.getPath();
                reverse(path.begin(), path.end()); //Reverse the path 
                returnNodePath.setPath(path);
                nodePath = &returnNodePath;
            }

            // UC_ELEVATOR_FIX_20261105b: TravelNodePath::getComplete() is true for
            // every non-walk link, also when the link has no stored points
            // (35 transport links in the graph, among them Undercity 1634->1635,
            // 1637->1636 and 1638->1639). The reverse-path fallbacks above are
            // then never reached and the leg added no point at all: the walk
            // before the stop ran straight on to the first point after the
            // ride (the dock hop at the other level, 96 yd up -> DROP_GUARD).
            // An empty leg of a passenger transport is now the reverse link's
            // stored ride when that one runs exactly between these two stops,
            // otherwise the straight ride departure stop -> arrival stop.
            // Doors (no floor) keep their old handling; links with points are
            // untouched.
            TravelNodePath emptyLegNodePath;
            if (nodePath && nodePath->getPathType() == TravelNodePathType::transport && nodePath->getPathObject() &&
                nodePath->getPath().empty() && WorldPosition::IsPassengerTransport(uint32(nodePath->getPathObject())))
            {
                std::vector<WorldPosition> leg = EmptyTransportLeg(prevNode, node);
                if (!leg.empty())
                {
                    emptyLegNodePath = *nodePath;
                    emptyLegNodePath.setPath(leg);
                    nodePath = &emptyLegNodePath;
                }
            }

            if (!nodePath || !nodePath->getComplete()) //If we can not build a path just try to move to the node.
            {
                travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_NODE);
            }
            else if (nodePath->getPathType() == TravelNodePathType::areaTrigger) //Teleport to next node.
            {
                travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_AREA_TRIGGER, nodePath->getPathObject()); //Entry point
                travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_AREA_TRIGGER, nodePath->getPathObject());     //Exit point
            }
            else if (nodePath->getPathType() == TravelNodePathType::staticPortal) //Teleport to next node.
            {
                travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_STATIC_PORTAL, nodePath->getPathObject()); //Entry point
                travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_STATIC_PORTAL, nodePath->getPathObject());     //Exit point
            }
            else if (nodePath->getPathType() == TravelNodePathType::transport) //Move onto transport
            {
                // UC_ELEVATOR_FIX_20261104:
                // (a) A leg over an object nobody can stand on (an Undercity
                //     elevator door) is walked: boarding it can never succeed.
                // (b) An elevator leg (both ends of the stored path straight
                //     above one another) starts at the stop on the departure
                //     side. The up-legs have no stored path and reuse the
                //     reversed down-leg (above), which started at the upper
                //     stop: the bot boarded the car at the top from below,
                //     rode it down, then walked to the upper exit (DROP_GUARD
                //     snap_drop, drop 96). The first transport point is the
                //     boarding dock and the last the arrival stop
                //     (TravelPath::getNextPoint, RecordTransportLeg).
                std::vector<WorldPosition> legPath = nodePath->getPath();
                uint32 const legObject = nodePath->getPathObject();

                if (legObject && !WorldPosition::IsPassengerTransport(legObject))
                    travelPath.addPath(legPath, PathNodeType::NODE_PATH);
                else
                {
                    if (legPath.size() >= 2)
                    {
                        WorldPosition const& first = legPath.front();
                        WorldPosition const& last = legPath.back();
                        WorldPosition const& departure = *prevNode->getPosition();
                        bool const vertical = first.getMapId() == last.getMapId() &&
                            first.sqDistance2d(last) < INTERACTION_DISTANCE * INTERACTION_DISTANCE &&
                            std::fabs(first.getZ() - last.getZ()) >= INTERACTION_DISTANCE;
                        if (vertical && departure.getMapId() == first.getMapId() &&
                            std::fabs(last.getZ() - departure.getZ()) < std::fabs(first.getZ() - departure.getZ()))
                            std::reverse(legPath.begin(), legPath.end());

                        // UC_ELEVATOR_FIX_20261105: (c) the leg runs from the
                        // departure stop to the arrival stop. A car with a
                        // pause in between (Undercity lift C 20649: -40.8 /
                        // 14.7 / 55.7) stores 1639->1638 as the middle pause
                        // -> bottom segment, so the "up" leg ended at the
                        // pause 41 yd under the upper hall and the arrival
                        // dock could never match the car. When the leg does
                        // not start at the departure stop or not end at the
                        // arrival stop, it is the straight ride between them.
                        WorldPosition const& arrival = *node->getPosition();
                        GameObjectInfo const* legInfo = legObject ? sGOStorage.LookupEntry<GameObjectInfo>(legObject) : nullptr;
                        float const stopSq = INTERACTION_DISTANCE * INTERACTION_DISTANCE;
                        if (vertical && legInfo && legInfo->type == GAMEOBJECT_TYPE_TRANSPORT &&
                            departure.getMapId() == first.getMapId() && arrival.getMapId() == first.getMapId() &&
                            departure.sqDistance2d(first) < stopSq && arrival.sqDistance2d(first) < stopSq &&
                            std::fabs(arrival.getZ() - departure.getZ()) >= INTERACTION_DISTANCE &&
                            (legPath.front().sqDistance(departure) >= stopSq || legPath.back().sqDistance(arrival) >= stopSq))
                            legPath = { departure, arrival };
                    }

                    travelPath.addPath(legPath, PathNodeType::NODE_TRANSPORT, legObject);
                }
                //travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_TRANSPORT, nodePath->getPathObject()); //Departure point
                //travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_TRANSPORT, nodePath->getPathObject());     //Arrival point        
            }
            else if (nodePath->getPathType() == TravelNodePathType::flightPath) //Use the flightpath
            {
                travelPath.addPath(nodePath->getPath(), PathNodeType::NODE_FLIGHTPATH, nodePath->getPathObject());
                //travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_FLIGHTPATH, nodePath->getPathObject()); //Departure point
                //travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_FLIGHTPATH, nodePath->getPathObject());     //Arrival point        
            }
            else if (nodePath->getPathType() == TravelNodePathType::teleportSpell)
            {
                travelPath.addPoint(*prevNode->getPosition(), PathNodeType::NODE_TELEPORT, nodePath->getPathObject());
                travelPath.addPoint(*node->getPosition(), PathNodeType::NODE_TELEPORT, nodePath->getPathObject());
            }
            else
            {
                std::vector<WorldPosition> path = nodePath->getPath();

                if (path.size() > 1 && node != nodes.back()) //Remove the last point since that will also be the start of the next path.
                    path.pop_back();

                if (path.size() > 1 && prevNode->isPortal() && nodePath->getPathType() != TravelNodePathType::areaTrigger) //Do not move to the area trigger if we don't plan to take the portal.
                    path.erase(path.begin());

                if (path.size() > 1 && prevNode->isTransport() && nodePath->getPathType() != TravelNodePathType::transport) //Do not move to the transport if we aren't going to take it.
                    path.erase(path.begin());

                travelPath.addPath(path, PathNodeType::NODE_PATH);
            }
        }
        prevNode = node;
    }

    if (!pathToEnd.empty())
    {
        travelPath.addPath(pathToEnd, PathNodeType::NODE_PATH);
    }

    return travelPath;
}

std::ostringstream TravelNodeRoute::print()
{
    std::ostringstream out;

    out << sPlayerbotAIConfig.GetTimestampStr();
    out << "+00" << ",0," << "\"LINESTRING(";

    for (auto& node : nodes)
    {
        out << std::fixed << node->getPosition()->getDisplayX() << " " << node->getPosition()->getDisplayY() << ",";
    }

    out << ")\"";

    return out;
}

TravelNodeMap::TravelNodeMap(TravelNodeMap* baseMap)
{
    TravelNode* newNode;

    baseMap->m_nMapMtx.lock_shared();

    for (auto& node : baseMap->getNodes())
    {
        addNode(*node->getPosition(), node->getName(), node->isImportant(), true, node->isTransport(), node->getTransportId());
    }

    for (auto& node : baseMap->getNodes())
    {
        newNode = getNode(node);

        for (auto& path : *node->getPaths())
        {
            TravelNode* endNode = getNode(path.first);

            newNode->setPathTo(endNode, path.second);
        }
    }

    baseMap->m_nMapMtx.unlock_shared();
}

TravelNode* TravelNodeMap::addNode(WorldPosition pos, std::string preferedName, bool isImportant, bool checkDuplicate, bool transport, uint32 transportId)
{
    TravelNode* newNode;

    if (checkDuplicate)
    {
        newNode = getNode(pos, nullptr, 5.0f);
        if (newNode)
            return newNode;
    }

    std::string finalName = preferedName;

    if (!isImportant)
    {
        std::regex last_num("[[:digit:]]+$");
        finalName = std::regex_replace(finalName, last_num, "");
        uint32 nameCount = 1;

        for (auto& node : getNodes(pos))
        {
            if (node->getName().find(preferedName + std::to_string(nameCount)) != std::string::npos)
                nameCount++;
        }

        if(nameCount)
            finalName += std::to_string(nameCount);
    }

    newNode = new TravelNode(pos, finalName, isImportant);

    m_nodes.push_back(newNode);
    m_map_nodes[pos.getMapId()].push_back(newNode);

    return newNode;
}

void TravelNodeMap::removeNode(TravelNode* node)
{
    m_gossipTaxiNodes.erase(node); // GOBLIN_GOSSIP_TAXI_20261022: never keep a deleted node
    m_organicOnlyNodes.erase(node); // TRAVEL_GRAPH_FALLBACK_M1_20261025

    node->removeLinkTo(NULL, true);

    uint32 mapId = node->getMapId();

    for (auto& tnode : m_map_nodes[mapId])
    {
        if (tnode == node)
        {
            delete tnode;
            tnode = nullptr;
        }
    }

    for (auto& tnode : m_nodes)
    {
        if (tnode == node)
        {
            tnode = nullptr;
        }
    }

    m_nodes.erase(std::remove(m_nodes.begin(), m_nodes.end(), nullptr), m_nodes.end());
    m_map_nodes[mapId].erase(std::remove(m_map_nodes[mapId].begin(), m_map_nodes[mapId].end(), nullptr), m_map_nodes[mapId].end());
}

void TravelNodeMap::fullLinkNode(TravelNode* startNode, Unit* bot)
{
    WorldPosition* startPosition = startNode->getPosition();
    std::vector<TravelNode*> linkNodes = getNodes(*startPosition);

    for (auto& endNode : linkNodes)
    {
        if (endNode == startNode)
            continue;

        if (startNode->hasLinkTo(endNode))
            continue;

        startNode->buildPath(endNode, bot);
        endNode->buildPath(startNode, bot);
    }

    startNode->setLinked(true);
}

std::vector<TravelNode*> TravelNodeMap::getNodes(WorldPosition pos, float range, uint32 transportEntry)
{
    std::vector<TravelNode*> retVec;
    for (auto& node : m_map_nodes[pos.getMapId()])
    {
        if (range >= 0 && node->getDistance(pos) > range)
            continue;

        if (transportEntry && node->getTransportId() != transportEntry)
            continue;

        retVec.push_back(node);
    }

    std::sort(retVec.begin(), retVec.end(), [pos](TravelNode* i, TravelNode* j) { return i->getPosition()->distance(pos) < j->getPosition()->distance(pos); });

    return retVec;
}

TravelNode* TravelNodeMap::getNode(WorldPosition pos, std::vector<WorldPosition>& ppath, Unit* bot, float range)
{
    if (bot && !bot->IsInWorld())
        return NULL;

    uint32 c = 0;

    std::vector<TravelNode*> nodes = sTravelNodeMap.getNodes(pos, range);
    for (auto& node : nodes)
    {
        if (!bot || pos.canPathTo(*node->getPosition(), bot))
            return node;

        c++;

        if (c > 5) //Max 5 attempts
            break;
    }

    return NULL;
}

TravelNodeRoute TravelNodeMap::getRoute(TravelNode* start, TravelNode* goal, Unit* unit)
{
    return getRoute(start, goal, unit, travelRouteSafetyContext(unit));
}

TravelNodeRoute TravelNodeMap::getRoute(TravelNode* start, TravelNode* goal, Unit* unit, route_safety::Context const& safety)
{
    float unitSpeed = unit ? unit->GetSpeed(MOVE_RUN) : 7.0f;
    uint32 safetySkipped = 0;

    if (start == goal)
        return TravelNodeRoute();

    if(!start->hasRouteTo(goal))
        return TravelNodeRoute();

    //Basic A* algoritm
    std::unordered_map<TravelNode*, TravelNodeStub> m_stubs;

    TravelNodeStub* startStub = &m_stubs.insert(std::make_pair(start, TravelNodeStub(start))).first->second;

    TravelNodeStub* currentNode, * childNode;

    float f, g, h;

    std::vector<TravelNodeStub*> open, closed;

    std::vector<TravelNode*> portNodes;

    Player* bot = dynamic_cast<Player*>(unit);
    PlayerbotAI* const botAi = bot ? GetBotAI(bot) : nullptr;
    auto const roster = bot ? bot->GetRouteRoster() : nullptr;
    uint32 const routeSeed = roster ? roster->leader.GetCounter() : (bot ? bot->GetGUIDLow() : 0);
    if (bot)
    {
        PlayerbotAI* ai = botAi;
        if (ai)
        {
            AiObjectContext* context = ai->GetAiObjectContext();

            if (ai->HasCheat(BotCheatMask::gold))
                startStub->currentGold = 10000000;
            else {
                startStub->currentGold = 9999999;
                for (ObjectGuid guid : AI_VALUE(std::list<ObjectGuid>, "group members"))
                {
                    Player* player = sObjectMgr.GetPlayer(guid);

                    if (!player)
                        continue;

                    if (!ai->IsGroupLeader() && player != bot)
                        continue;

                    if (!ai->IsSafe(player))
                    {
                        startStub->currentGold = 0;
                        continue;
                    }

                    if (!GetBotAI(player))
                        continue;

                    startStub->currentGold = std::min(startStub->currentGold, PAI_VALUE2(uint32, "free money for", (uint32)NeedMoneyFor::travel));
                }
            }

            if (!ai->IsRealPlayer())
                startStub->currentGold = std::min(startStub->currentGold, bot->GetMoney());

            if (AI_VALUE2(bool, "action useful", "hearthstone") && bot->IsAlive())
            {
                TravelNode* homeNode = sTravelNodeMap.getNode(AI_VALUE(WorldPosition, "home bind"), nullptr, 50.0f);
                if (homeNode)
                {
                    PortalNode* portNode = new PortalNode(start);
                    portNode->SetPortal(start, homeNode, 8690);

                    childNode = &m_stubs.insert(std::make_pair(portNode, TravelNodeStub(portNode))).first->second;

                    childNode->m_g = std::max((uint32)2, (10 - AI_VALUE(uint32, "death count")) * MINUTE); //If we can walk there in 10 minutes, walk instead.
                    childNode->m_h = childNode->dataNode->fDist(goal) / unitSpeed;
                    childNode->m_f = childNode->m_g + childNode->m_h;

                    open.push_back(childNode);
                    std::push_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });
                    childNode->open = true;
                    portNodes.push_back(portNode);
                }
            }
        }
        else
            startStub->currentGold = bot->GetMoney();       

        std::vector<uint32> teleSpells = { 3561,3562,3563,3565,3566,3567,18960 };

        for (auto spellId : teleSpells)
        {
            if (!bot->IsAlive())
                continue;

            if (bot->IsInCombat())
                continue;

            if (!bot->HasSpell(spellId))
                continue;

            if (!sServerFacade.IsSpellReady(bot, spellId))
                continue;

            if (!sSpellMgr.GetSpellTargetPosition(spellId))
                continue;

            if (ai)
            {
                AiObjectContext* context = ai->GetAiObjectContext();
                if (AI_VALUE2(uint32, "has reagents for", spellId) == 0)
                    continue;
            }

            WorldPosition telePos(sSpellMgr.GetSpellTargetPosition(spellId));

            TravelNode* homeNode = sTravelNodeMap.getNode(telePos, nullptr, 10.0f);

            if (!homeNode)
                continue;

            PortalNode* portNode = new PortalNode(start);
            portNode->SetPortal(start, homeNode, spellId);

            childNode = &m_stubs.insert(std::make_pair(portNode, TravelNodeStub(portNode))).first->second;

            childNode->m_g = MINUTE; //If we can walk there in a minute. Walk instead.
            childNode->m_h = childNode->dataNode->fDist(goal) / unitSpeed;
            childNode->m_f = childNode->m_g + childNode->m_h;

            open.push_back(childNode);
            std::push_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });
            childNode->open = true;
            portNodes.push_back(portNode);
        }
    }

    if (open.size() == 0 && !start->hasRouteTo(goal))
    {
        for (auto node : portNodes) delete node;
        return TravelNodeRoute();
    }

    std::make_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });

    open.push_back(startStub);
    std::push_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });
    startStub->open = true;

    while (!open.empty())
    {
        std::sort(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });

        currentNode = open.front(); // pop n node from open for which f is minimal

        std::pop_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });
        open.pop_back();
        currentNode->open = false;

        currentNode->close = true;
        closed.push_back(currentNode);

        if (currentNode->dataNode == goal)
        {
            TravelNodeStub* parent = currentNode->parent;

            std::vector<TravelNode*> path;

            path.push_back(currentNode->dataNode);

            while (parent != nullptr)
            {
                path.push_back(parent->dataNode);
                parent = parent->parent;
            }

            std::reverse(path.begin(), path.end());

            return TravelNodeRoute(path, portNodes);
        }

        for (const auto& link : *currentNode->dataNode->getLinks())// for each successor n' of n
        {
            TravelNode* linkNode = link.first;

            float linkCost = link.second->getCost(unit, currentNode->currentGold);

            if (linkCost <= 0)
                continue;

            if (safety.active && !linkAllowed(currentNode->dataNode, linkNode, link.second, safety))
            {
                ++safetySkipped;
                continue;
            }

            if (bot)
            {
                WorldPosition const* from = currentNode->dataNode->getPosition();
                WorldPosition const* to = linkNode->getPosition();
                linkCost *= GetStableRouteCostMultiplier(routeSeed,
                    from->getMapId(), from->getX(), from->getY(),
                    to->getMapId(), to->getX(), to->getY());
            }

            childNode = &m_stubs.insert(std::make_pair(linkNode, TravelNodeStub(linkNode))).first->second;

            g = currentNode->m_g + linkCost; // stance from start + distance between the two nodes
            if ((childNode->open || childNode->close) && childNode->m_g <= g) // n' is already in opend or closed with a lower cost g(n')
                continue; // consider next successor
            float distance = childNode->dataNode->fDist(goal);

            if (distance == FLT_MAX)
                continue;

            h = distance / unitSpeed;
            f = g + h; // compute f(n')
            childNode->m_f = f;
            childNode->m_g = g;
            childNode->m_h = h;
            childNode->parent = currentNode;

            if (bot && ((botAi && !botAi->IsRealPlayer()) || !bot->isTaxiCheater()))
            {
                uint32 const price = link.second->getPrice();
                childNode->currentGold = price <= currentNode->currentGold ? currentNode->currentGold - price : 0;
            }

            if (childNode->close)
                childNode->close = false;
            if (!childNode->open)
            {
                open.push_back(childNode);
                std::push_heap(open.begin(), open.end(), [](TravelNodeStub* i, TravelNodeStub* j) {return i->m_f < j->m_f; });
                childNode->open = true;
            }
        }
    }

    for (auto node : portNodes) delete node;

    if (safetySkipped)
        noteRouteSafety("route_blocked");

    return TravelNodeRoute();
}

TravelNodeRoute TravelNodeMap::getRoute(WorldPosition startPos, WorldPosition endPos, std::vector<WorldPosition>& startPath, std::vector<WorldPosition>& endPath, Unit* unit, route_safety::Context const* safetyOverride)
{
    if (m_nodes.empty())
        return TravelNodeRoute();

    // Resolve ownership/group policy once for all candidate pairs.
    route_safety::Context const safety = safetyOverride ? *safetyOverride : travelRouteSafetyContext(unit);
    uint32 transportEntry = 0;

    if (unit && unit->GetTransport())
        transportEntry = unit->GetTransport()->GetEntry();

    std::vector<WorldPosition> newStartPath;
    std::vector<TravelNode*> startNodes = getNodes(startPos, -1, transportEntry), endNodes = getNodes(endPos);

    // Historical node tags are retained in storage. All synthetic bots may
    // use these walk and gossip endpoints. Preserve filtering for other units.
    Player* const player = dynamic_cast<Player*>(unit);
    if ((!m_gossipTaxiNodes.empty() || !m_organicOnlyNodes.empty()) && !ai::GenericBotFixApplies(player))
    {
        auto privateNode = [this](TravelNode* node) { return isGossipTaxiNode(node) || isOrganicOnlyNode(node); };
        startNodes.erase(std::remove_if(startNodes.begin(), startNodes.end(), privateNode), startNodes.end());
        endNodes.erase(std::remove_if(endNodes.begin(), endNodes.end(), privateNode), endNodes.end());
    }

    if (startNodes.empty() || endNodes.empty())
    {
        uc_route_diag::Note("reject=no_candidates start=%u end=%u", unsigned(startNodes.size()), unsigned(endNodes.size()));
        return TravelNodeRoute();
    }    

    uint32 startNr = std::min(5, (int)startNodes.size());
    uint32 endNr = std::min(5, (int)endNodes.size());

    //Partial sort to get the closest 5 nodes at the begin of the array.        
    std::partial_sort(startNodes.begin(), startNodes.begin() + startNr, startNodes.end(), [startPos](TravelNode* i, TravelNode* j) {return i->getPosition()->sqDistance(startPos) < j->getPosition()->sqDistance(startPos); });
    startNodes.resize(startNr);

    // TRAVEL_GRAPH_REPAIR_20261031 (G3, all bots): a vessel stop is a start
    // node of last resort. The first start node with a route wins below; a
    // stop on the water/in the air (above all one without a dock, such as
    // the Sparkwater pier ship) used to win for everyone within 20 yd and
    // started every route with the boat. Bots on a transport keep the order.
    if (!transportEntry)
        std::stable_partition(startNodes.begin(), startNodes.end(), [](TravelNode* node) { return !isVesselNode(node); });
    std::partial_sort(endNodes.begin(), endNodes.begin() + endNr, endNodes.end(), [endPos](TravelNode* i, TravelNode* j) {return i->getPosition()->sqDistance(endPos) < j->getPosition()->sqDistance(endPos); });
    endNodes.resize(endNr);

    uint64 uid = urand(0, UINT32_MAX) * urand(0, UINT32_MAX);

    std::vector<TravelNode*> badStartNodes, badEndNodes;

    if (uc_route_diag::current)
        for (size_t i = 0; i < startNodes.size(); ++i)
        {
            WorldPosition const& p = *startNodes[i]->getPosition();
            uc_route_diag::Note("candidate=%u name=%s pos=%.2f,%.2f,%.2f dist=%.2f", unsigned(i), startNodes[i]->getName().c_str(), p.getX(), p.getY(), p.getZ(), p.distance(startPos));
        }
    //Cycle over the combinations of these 5 nodes.
    for (auto& endNode : endNodes)
    {
        endPath.clear();
        for (auto& startNode : startNodes)
        {
            if (std::find(badStartNodes.begin(), badStartNodes.end(), startNode) != badStartNodes.end())
                continue;

            WorldPosition startNodePosition = *startNode->getPosition();
            WorldPosition endNodePosition = *endNode->getPosition();

            float maxStartDistance = startNode->isTransport() ? 20.0f : 1.0f;

            uc_route_diag::Note("pair start=%s@%.2f,%.2f,%.2f end=%s@%.2f,%.2f,%.2f", startNode->getName().c_str(), startNodePosition.getX(), startNodePosition.getY(), startNodePosition.getZ(), endNode->getName().c_str(), endNodePosition.getX(), endNodePosition.getY(), endNodePosition.getZ());
            TravelNodeRoute route = getRoute(startNode, endNode, unit, safety);

            if (transportEntry)
                return route;

            if (route.isEmpty())
            {
                uc_route_diag::Note("reject=graph_route_empty");
                continue;
            }

            if (endPath.empty())
            {
                if (endPos.mapid == startPos.mapid)
                {
                    endPath = endNodePosition.getPathTo(endPos, unit);

                    bool hasPath = endPos.isPathTo(endPath, 1.0f);

                    if (!hasPath)
                    {
                        WorldPosition surfaceNode = endNodePosition;
                        WorldPosition surfaceEnd = endPos;
                        if (surfaceNode.setAtWaterSurface() || surfaceEnd.setAtWaterSurface())
                        {
                            endPath = surfaceNode.getPathTo(surfaceEnd, unit);
                            // Surface arrival is not the chest. Keep it only when the
                            // real underwater Z can be appended without a collision.
                            if (endPos.isUnderWater())
                                hasPath = endPos.extendPathUnderWater(endPath, unit);
                            else
                                hasPath = surfaceEnd.isPathTo(endPath, 1.0f);
                        }
                    }

                    if (!hasPath)
                    {
                        uc_route_diag::Note("reject=end_connection points=%u", unsigned(endPath.size()));
                        route.cleanTempNodes();
                        endPath.clear();
                        badEndNodes.push_back(endNode);
                        break;
                    }
                }
                else
                    endPath = {*endNode->getPosition(), endPos};

                if (!walkAllowed(endPath, safety))
                {
                    route.cleanTempNodes();
                    endPath.clear();
                    badEndNodes.push_back(endNode);
                    break;
                }
            }

            //Check if the bot can actually walk to this start position.
            newStartPath = startPath;

            bool hasPath = (startNodePosition.cropPathTo(newStartPath, maxStartDistance));

            if (!hasPath)
            {
                newStartPath = startPos.getPathTo(startNodePosition, unit);
                hasPath = startNodePosition.isPathTo(newStartPath, maxStartDistance);
            }

            if (!hasPath)
            {
                WorldPosition surfaceStart = startPos;
                WorldPosition surfaceNode = startNodePosition;
                if (surfaceStart.setAtWaterSurface() || surfaceNode.setAtWaterSurface())
                {
                    newStartPath = surfaceStart.getPathTo(surfaceNode, unit);
                    hasPath = surfaceNode.isPathTo(newStartPath, maxStartDistance);
                }
            }

            if (hasPath && walkAllowed(newStartPath, safety))
            {
                startPath = std::move(newStartPath);

                if (sPlayerbotAIConfig.hasLog("deadzone.csv"))
                {
                    PathFindResult fromResult = testPathToLoop(startPos, startNodePosition, unit, uid, {startPos, startNodePosition}, "start");

                    PathFindResult toResult = testPathToLoop(endNodePosition, endPos, unit, uid, {endNodePosition, endPos}, "end");                

                    std::vector<WorldPosition> routePoints;
                    for (auto& p : route.getNodes())
                        routePoints.push_back(*p->getPosition());
                    testPathToLoop(startPos, endPos, unit, uid, routePoints, "route");
                }

                return route;
            }           

            route.cleanTempNodes();
            uc_route_diag::Note("reject=start_connection points=%u tolerance=%.1f", unsigned(newStartPath.size()), maxStartDistance);
            badStartNodes.push_back(startNode);
        }
    }

    // PORTAL_ZONE_START_20261127: no start/end pair connected. A bot inside the
    // zone of Deeprun portal 2166 or 2175 starts at that portal node (navmesh
    // seam, node at trigger z - 4: DeeprunPortalStart.h). Only towards the map
    // behind the portal and only when the route's first step is the portal;
    // the existing area-trigger handling then uses it.
    if (!transportEntry)
    {
        for (TravelNode* portalNode : getNodes(startPos, portal_zone_start::kNodeRange))
        {
            if (!ai::GenericBotFixApplies(player) && (isGossipTaxiNode(portalNode) || isOrganicOnlyNode(portalNode)))
                continue;

            for (auto const& link : *portalNode->getLinks())
            {
                TravelNodePath* const portalLink = link.second;
                if (!portalLink || portalLink->getPathType() != TravelNodePathType::areaTrigger)
                    continue;

                uint32 const triggerId = uint32(portalLink->getPathObject());
                if (!portal_zone_start::IsDeeprunPortalTrigger(triggerId))
                    continue;

                AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(triggerId);
                bool const inZone = atEntry && IsPointInAreaTriggerZone(atEntry, startPos.getMapId(), startPos.getX(), startPos.getY(), startPos.getZ(), 0.5f);
                if (!portal_zone_start::Applies(triggerId, inZone, startPos.getMapId(), portalNode->getMapId(), link.first->getMapId(), endPos.getMapId()))
                    continue;

                std::vector<WorldPosition> const portalStartPath = { startPos };
                if (!walkAllowed(portalStartPath, safety))
                    continue;

                for (auto& endNode : endNodes)
                {
                    TravelNodeRoute route = getRoute(portalNode, endNode, unit, safety);
                    if (route.isEmpty())
                        continue;

                    // Destination on the other map: same end leg as above.
                    std::vector<WorldPosition> portalEndPath = { *endNode->getPosition(), endPos };
                    if (route.getNodes().size() < 2 || route.getNodes()[0] != portalNode || route.getNodes()[1] != link.first ||
                        !walkAllowed(portalEndPath, safety))
                    {
                        route.cleanTempNodes();
                        continue;
                    }

                    startPath = portalStartPath;
                    endPath = std::move(portalEndPath);
                    return route;
                }
            }
        }
    }

    
    if (sPlayerbotAIConfig.hasLog("deadzone.csv"))
    {
        for (auto& startNode : badStartNodes)
        {
            PathFindResult result = testPathToLoop(startPos ,* startNode->getPosition(), unit, uid, {}, "start");
        }
        for (auto& endNode : badEndNodes)
        {
            PathFindResult result = testPathToLoop(*endNode->getPosition() , endPos, unit, uid, {}, "end");
        }
    }

    Player* bot = dynamic_cast<Player*>(unit);
    if (bot)
    {
        PlayerbotAI* ai = GetBotAI(bot);
        AiObjectContext* context = ai ? ai->GetAiObjectContext() : nullptr;
        if (ai && AI_VALUE2(bool, "action useful", "hearthstone"))
        {
            TravelNode* botNode = new TravelNode(startPos, "Bot Pos", false);
            botNode->setPoint(startPos);
            
            for (auto& endNode : endNodes)
            {
                TravelNodeRoute route = getRoute(botNode, endNode, bot, safety);
                if (!route.isEmpty())
                {
                    if (safety.active)
                    {
                        endPath = endNode->getPosition()->getPathTo(endPos, unit);
                        if (!endPos.isPathTo(endPath, 1.0f) || !walkAllowed(endPath, safety))
                        {
                            route.cleanTempNodes();
                            continue;
                        }
                    }
                    startPath.clear();
                    route.addTempNodes({botNode});
                    std::vector<WorldPosition> routePoints;
                    for (auto& p : route.getNodes())
                        routePoints.push_back(*p->getPosition());
                    testPathToLoop(startPos, endPos, unit, uid, routePoints, "route");
                    return route;
                }
            }
            delete botNode;
        }
    }

    return TravelNodeRoute();
}

TravelPath TravelNodeMap::getFullPath(WorldPosition startPos, WorldPosition endPos, Unit* unit,
    route_safety::Context const* safetyOverride)
{
    TravelPath movePath;
    std::vector<WorldPosition> beginPath, endPath;

    // TEMP UC_NO_ROUTE_DIAG_20261108. No extra pathfinding or geometry queries.
    static std::mutex ucDiagMutex;
    static std::unordered_map<uint32, uint32> ucDiagLast;
    Player* const ucBot = dynamic_cast<Player*>(unit);
    bool ucCapture = ucBot && TravelMgr::OrganicDiagEnabled(ucBot) &&
        startPos.getMapId() == 0 && std::fabs(startPos.getX() - 1628.3f) <= 3.0f &&
        std::fabs(startPos.getY() - 198.1f) <= 3.0f && std::fabs(startPos.getZ() + 40.6f) <= 3.0f;
    uint32 const ucNow = WorldTimer::getMSTime();
    if (ucCapture)
    {
        std::lock_guard<std::mutex> lock(ucDiagMutex);
        auto const it = ucDiagLast.find(ucBot->GetGUIDLow());
        ucCapture = it != ucDiagLast.end() ? uint32(ucNow - it->second) >= 60000 : ucDiagLast.size() < 8192;
    }
    uc_route_diag::Capture ucData;
    uc_route_diag::Scope ucScope(ucCapture ? &ucData : nullptr);
    beginPath = endPos.getPathFromPath({ startPos }, unit, 40);

    Player* const fallbackPlayer = dynamic_cast<Player*>(unit);
    bool const noRouteSnapApplies = fallbackPlayer && ai::GenericBotFixApplies(fallbackPlayer);

    // NO_ROUTE_FIX_20261027: the navmesh path made no step because the bot
    // stands off the mesh (core FindWalkPoly found no start polygon). Bots
    // route from the nearest mesh point in a bounded column; the path starts
    // { bot, mesh point }, so the bot walks/drops onto it.
    WorldPosition routeStart = startPos;
    float noRouteSnapDz = 0.0f;       // NO_ROUTE_DIAG_20261027
    // NO_ROUTE_SAFETY_20261027: why the snap was (not) used, for start_snap=.
    no_route_fix::SnapOutcome noRouteSnapOutcome = no_route_fix::SnapOutcome::None;
    if (noRouteSnapApplies)
    {
        no_route_fix::StartState state;
        state.organic = true; // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_NO_ROUTE_SNAP: field means "snap applies"
        state.sameMap = startPos.getMapId() == endPos.getMapId() && fallbackPlayer->GetMapId() == startPos.getMapId();
        state.beginPathSize = beginPath.size();
        state.onTransport = fallbackPlayer->GetTransport() != nullptr;
        state.taxiFlight = fallbackPlayer->IsTaxiFlying();
        state.inWater = fallbackPlayer->IsInWater();

        // ClosestCorrectPoint asserts finite coordinates.
        if (no_route_fix::ShouldTrySnap(state) &&
            std::isfinite(startPos.getX()) && std::isfinite(startPos.getY()) && std::isfinite(startPos.getZ()))
        {
            noRouteSnapOutcome = no_route_fix::SnapOutcome::Fail;
            WorldPosition snapped = startPos;
            if (snapped.ClosestCorrectPoint(no_route_fix::kSnapRange, no_route_fix::kSnapHeight, fallbackPlayer->GetInstanceId()) &&
                no_route_fix::AcceptSnap(snapped.getX() - startPos.getX(), snapped.getY() - startPos.getY(), snapped.getZ() - startPos.getZ()))
            {
                noRouteSnapDz = snapped.getZ() - startPos.getZ();
                // NO_ROUTE_SAFETY_20261027: bot -> snapped becomes one straight
                // spline leg (no pathfinding, no collision). Height rule first;
                // only then one LOS ray (vmap + dynamic objects) and the path.
                noRouteSnapOutcome = no_route_fix::ClassifySnapHeight(noRouteSnapDz);
                if (noRouteSnapOutcome == no_route_fix::SnapOutcome::Ok)
                {
                    // The bot's own map (its instance and dynamic objects), +0.5 yd
                    // like WorldPosition::IsInLineOfSight, same per-core call.
                    Map* const losMap = fallbackPlayer->GetMap();
                    float const losLift = 0.5f;
#if defined(MANGOSBOT_TWO) || MAX_EXPANSION == 2
                    bool const losClear = losMap && losMap->IsInLineOfSight(startPos.getX(), startPos.getY(), startPos.getZ() + losLift,
                        snapped.getX(), snapped.getY(), snapped.getZ() + losLift, 0, true);
#else
                    bool const losClear = losMap && losMap->isInLineOfSight(startPos.getX(), startPos.getY(), startPos.getZ() + losLift,
                        snapped.getX(), snapped.getY(), snapped.getZ() + losLift, true);
#endif
                    uc_route_diag::Note("snap_los clear=%u dz=%.2f", unsigned(losClear), noRouteSnapDz);
                    std::vector<WorldPosition> snapPath;
                    if (losClear)
                        snapPath = endPos.getPathFromPath({ startPos, snapped }, unit, 40);
                    noRouteSnapOutcome = no_route_fix::DecideSnap(noRouteSnapDz, losClear,
                        no_route_fix::SnapPathUsable(snapPath.size()));
                    if (noRouteSnapOutcome == no_route_fix::SnapOutcome::Ok)
                    {
                        beginPath = snapPath;
                        routeStart = snapped;
                    }
                }
            }
        }
    }

    uc_route_diag::Note("snap outcome=%u dz=%.2f begin_points=%u", unsigned(noRouteSnapOutcome), noRouteSnapDz, unsigned(beginPath.size()));
    // ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A2_CORRECTION: preserve snap
    // provenance across each return, path caching and clipping.
    auto const markSnap = [noRouteSnapOutcome](TravelPath path)
    {
        if (noRouteSnapOutcome == no_route_fix::SnapOutcome::Ok)
            path.MarkStartSnap();
        return path;
    };
    route_safety::Context const safety = safetyOverride ? *safetyOverride : travelRouteSafetyContext(unit);
    if (endPos.isPathTo(beginPath,sPlayerbotAIConfig.spellDistance) && walkAllowed(beginPath, safety)) //If we can get within spell distance a longer route won't help.
        return markSnap(TravelPath(beginPath));

    //[[Node pathfinding system]]
                //We try to find nodes near the bot and near the end position that have a route between them.
                //Then bot has to move towards/along the route.
    // Shared read lock for the rest of this function; released on every exit
    // (previously the empty-route return below leaked it).
    std::shared_lock<std::shared_timed_mutex> nodeMapLock(sTravelNodeMap.m_nMapMtx);

    //Find the route of nodes starting at a node closest to the start position and ending at a node closest to the endposition.
    //Also returns longPath: The path from the start position to the first node in the route.
    // NO_ROUTE_FIX_20261027: routeStart == startPos unless a bot was snapped
    // (ALL_BOTS_GENERIC_FIX_SCOPE_20261115_NO_ROUTE_SNAP: any bot, not only organic).
    TravelNodeRoute route = sTravelNodeMap.getRoute(routeStart, endPos, beginPath, endPath, unit, &safety);

    if (route.isEmpty())
    {
        if (ucCapture)
        {
            bool emit = false;
            uint32 const emitNow = WorldTimer::getMSTime();
            {
                std::lock_guard<std::mutex> lock(ucDiagMutex);
                auto const it = ucDiagLast.find(ucBot->GetGUIDLow());
                if (it == ucDiagLast.end() || uint32(emitNow - it->second) >= 60000)
                {
                    ucDiagLast[ucBot->GetGUIDLow()] = emitNow;
                    emit = true;
                }
            }
            if (emit)
                Log::Instance().out(LOG_BOT_DIAG, "[UcNoRoute] bot=%s guid=%u from=%.2f,%.2f,%.2f to=%u:%.2f,%.2f,%.2f truncated=%u collision_checks=%u poly_height_checks=%u decisions=%s detail=%s", ucBot->GetName(), ucBot->GetGUIDLow(), startPos.getX(), startPos.getY(), startPos.getZ(), endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(), unsigned(ucData.truncated), ucData.collisionChecks, ucData.heightChecks, ucData.decisions.c_str(), ucData.text.c_str());
        }
        route.cleanTempNodes();

        // M1 uses the original navmesh prefix (getRoute only replaces it on
        // success). The existing map/distance/progress limits apply to all bots.
        bool const fallbackApplies = noRouteSnapApplies && fallbackPlayer->IsAlive() &&
            fallbackPlayer->IsInWorld() && fallbackPlayer->GetMap() && fallbackPlayer->GetMapId() == startPos.getMapId() &&
            !fallbackPlayer->GetMap()->Instanceable() &&
            !fallbackPlayer->InBattleGround() && !fallbackPlayer->GetTransport() &&
            !fallbackPlayer->IsTaxiFlying() && !fallbackPlayer->IsFlying();
        if (fallbackApplies)
        {
            bool const sameMap = startPos.getMapId() == endPos.getMapId() && !beginPath.empty() && beginPath.back().getMapId() == endPos.getMapId();
            float const total = sameMap ? startPos.distance(endPos) : 0.0f;
            float const remaining = sameMap ? beginPath.back().distance(endPos) : total;
            bool use = travel_fallback::ShouldUsePartialPath(fallbackApplies, sameMap, total, total - remaining, beginPath.size());
            if (use && !walkAllowed(beginPath, safety))
            {
                use = false;
                noteRouteSafety("fallback_refused");
            }

            if (TravelMgr::OrganicDiagEnabled(fallbackPlayer))
            {
                char detail[240];
                // NO_ROUTE_DIAG_20261027 / NO_ROUTE_SAFETY_20261027: start_snap =
                // none / fail / reject_up_<dz> / reject_fall_<dz> / reject_los / ok_<dz>.
                char snapText[24];
                no_route_fix::FormatSnapOutcome(snapText, sizeof(snapText), noRouteSnapOutcome, noRouteSnapDz);
                snprintf(detail, sizeof(detail), "getFullPath no node route to map=%u x=%.1f y=%.1f z=%.1f dist=%.1f walk_remaining=%.1f fallback=%s start_snap=%s (M1)",
                    endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ(), total, remaining, use ? "walk" : "none", snapText);
                TravelMgr::LogOrganicDiag(fallbackPlayer, organic_diag::Kind::NoRoute, uint32(travel_fallback::TargetKey(endPos.getMapId(), endPos.getX(), endPos.getY()) & 0xFFFFFFFu), detail);
            }

            if (use)
            {
                TravelPath partial = markSnap(TravelPath(beginPath));
                partial.MarkPartialWalk(travel_fallback::TargetKey(endPos.getMapId(), endPos.getX(), endPos.getY(), endPos.getZ()));
                return partial;
            }
        }

        return movePath;
    }

    movePath = route.buildPath(beginPath, endPath);
    if (safety.active || (noRouteSnapApplies && std::any_of(route.getNodes().begin(), route.getNodes().end(),
        [](TravelNode* node) { return sTravelNodeMap.isOrganicOnlyNode(node) || sTravelNodeMap.isGossipTaxiNode(node); })))
        movePath.MarkNativeTravel();

    route.cleanTempNodes();

    return markSnap(std::move(movePath));
}

bool TravelNodeMap::cropUselessNode(TravelNode* startNode)
{
    if (!startNode->isLinked() || startNode->isImportant())
        return false;

    std::vector<TravelNode*> ignore = { startNode };

    for (auto& node : getNodes(*startNode->getPosition(), 5000))
    {
        if (startNode == node)
            continue;

        if (node->getNodeMap(true).size() > node->getNodeMap(true, ignore).size())
            return false;
    }

    removeNode(startNode);

    return true;
}

TravelNode* TravelNodeMap::addZoneLinkNode(TravelNode* startNode)
{
    for (auto& path : *startNode->getPaths())
    {


        TravelNode* endNode = path.first;

        std::string zoneName = startNode->getPosition()->getAreaName(true, true);
        for (auto& pos : path.second.getPath())
        {
            std::string newZoneName = pos.getAreaName(true, true);
            if (zoneName != newZoneName)
            {
                if (!getNode(pos, NULL, 100.0f))
                {
                    std::string nodeName = zoneName + " to " + newZoneName;
                    return sTravelNodeMap.addNode(pos, nodeName, false, true);
                }
                zoneName = newZoneName;
            }

        }
    }

    return NULL;
}

TravelNode* TravelNodeMap::addRandomExtNode(TravelNode* startNode)
{
    std::unordered_map<TravelNode*, TravelNodePath> paths = *startNode->getPaths();

    if (paths.empty())
        return NULL;

    for (uint32 i = 0; i < 20; i++)
    {
        auto random_it = std::next(std::begin(paths), urand(0, paths.size() - 1));

        TravelNode* endNode = random_it->first;
        std::vector<WorldPosition> path = random_it->second.getPath();

        if (path.empty())
            continue;

        //Prefer to skip complete links
        if (endNode->hasLinkTo(startNode) && startNode->hasLinkTo(endNode) && !urand(0, 20))
            continue;

        //Prefer to skip no links
        if (!startNode->hasLinkTo(endNode) && !urand(0, 20))
            continue;

        WorldPosition point = path[urand(0, path.size() - 1)];

        if (!getNode(point, NULL, 100.0f))
            return sTravelNodeMap.addNode(point, startNode->getName(), false, true);
    }

    return NULL;
}

void TravelNodeMap::manageNodes(Unit* bot, bool mapFull)
{
    bool rePrint = false;

    if (!bot->IsInWorld())
        return;

    if (m_nMapMtx.try_lock())
    {

        TravelNode* startNode;
        TravelNode* newNode;

        for (auto startNode : m_nodes)
        {
            cropUselessNode(startNode);
        }

        //Pick random Node
        for (uint32 i = 0; i < (mapFull ? (uint32)20 : (uint32)1); i++)
        {
            std::vector<TravelNode*> rnodes = getNodes(WorldPosition(bot));

            if (!rnodes.empty())
            {
                uint32 j = urand(0, rnodes.size() - 1);

                startNode = rnodes[j];
                newNode = NULL;

                bool nodeDone = false;

                if (!nodeDone)
                    nodeDone = cropUselessNode(startNode);

                if (!nodeDone && !urand(0, 20))
                    newNode = addZoneLinkNode(startNode);

                if (!nodeDone && !newNode && !urand(0, 20))
                    newNode = addRandomExtNode(startNode);

                rePrint = nodeDone || rePrint || newNode;
            }

        }

        if (rePrint && (mapFull || !urand(0, 20)))
            printMap();

        m_nMapMtx.unlock();
    }

    sTravelNodeMap.m_nMapMtx.lock_shared();

    if (!rePrint && mapFull)
        printMap();

    m_nMapMtx.unlock_shared();
}

void TravelNodeMap::LoadMaps()
{
    sLog.outError("Trying to load all maps and tiles for node generation. Please ignore any maps that could not be loaded.");
    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;
        if (mapId == 0 || mapId == 1 || mapId == 530 || mapId == 571)
        {
#ifndef MANGOSBOT_TWO
            MMAP::MMapFactory::createOrGetMMapManager()->loadAllMapTiles(sWorld.GetDataPath(), mapId);
#else
            MMAP::MMapFactory::createOrGetMMapManager()->loadAllMapTiles(sWorld.GetDataPath(), mapId, 0);
#endif
        }
        else
        {
            MMAP::MMapFactory::createOrGetMMapManager()->loadMapInstance(sWorld.GetDataPath(), mapId, 0);
        }
    }

#ifndef MANGOSBOT_TWO
    for (uint32 i = 0; i < sMapStore.GetNumRows(); ++i)
    {
        if (!sMapStore.LookupEntry(i))
            continue;

        uint32 mapId = sMapStore.LookupEntry(i)->MapID;

        for (const auto& entry : boost::filesystem::directory_iterator(sWorld.GetDataPath() + "mmaps"))
        {
            if (entry.path().extension() == ".mmtile")
            {
                auto filename = entry.path().filename();
                auto fileNameString = filename.c_str();
                // trying to avoid string copy
                uint32 fileMapId = (fileNameString[0] - '0') * 100 + (fileNameString[1] - '0') * 10 + (fileNameString[2] - '0');
                if (fileMapId != mapId)
                    continue;

                uint32 x = (fileNameString[3] - '0') * 10 + (fileNameString[4] - '0');
                uint32 y = (fileNameString[5] - '0') * 10 + (fileNameString[6] - '0');

                if (!MMAP::MMapFactory::createOrGetMMapManager()->IsMMapIsLoaded(mapId, x, y))
                    MMAP::MMapFactory::createOrGetMMapManager()->loadMap(sWorld.GetDataPath(), mapId, x, y);
            }
        }
    }
#endif
}

void TravelNodeMap::generateNpcNodes()
{
    std::unordered_map<uint32, GuidPosition> bossMap;

    for (auto& creaturePair : WorldPosition().getCreaturesNear())
    {
        GuidPosition guidP(creaturePair);
        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(guidP.GetEntry());

        if (!cInfo)
            continue;

        uint32 flagMask = UNIT_NPC_FLAG_INNKEEPER | UNIT_NPC_FLAG_FLIGHTMASTER | UNIT_NPC_FLAG_SPIRITHEALER | UNIT_NPC_FLAG_SPIRITGUIDE;

        if (cInfo->NpcFlags & flagMask)
        {
            std::string nodeName = guidP.getAreaName(false);

            if (cInfo->NpcFlags & UNIT_NPC_FLAG_INNKEEPER)
                nodeName += " innkeeper";
            else if (cInfo->NpcFlags & UNIT_NPC_FLAG_FLIGHTMASTER)
                nodeName += " flightMaster";
            else if (cInfo->NpcFlags & UNIT_NPC_FLAG_SPIRITHEALER)
                nodeName += " spirithealer";
            else if (cInfo->NpcFlags & UNIT_NPC_FLAG_SPIRITGUIDE)
                nodeName += " spiritguide";

            TravelNode* node = sTravelNodeMap.addNode(guidP, nodeName, true, true);
        }
        else if (cInfo->Rank == 3)
        {
            std::string nodeName = cInfo->name;

            sTravelNodeMap.addNode(guidP, nodeName, true, true);
        }
        else if (cInfo->Rank == 1 && !guidP.isOverworld())
        {
            if (bossMap.find(cInfo->Entry) == bossMap.end())
                bossMap[cInfo->Entry] = guidP;
            else if (bossMap[cInfo->Entry])
                bossMap[cInfo->Entry] = GuidPosition();
        }
    }

    for (auto boss : bossMap)
    {
        GuidPosition guidP = boss.second;

        if (!guidP)
            continue;

        CreatureInfo const* cInfo = sObjectMgr.GetCreatureTemplate(guidP.GetEntry());

        if (!cInfo)
            continue;

        std::string nodeName = cInfo->name;

        sTravelNodeMap.addNode(guidP, nodeName, true, true);
    }
}

void TravelNodeMap::generateStartNodes()
{
    std::map<uint8, std::string> startNames;
    startNames[RACE_HUMAN] = "Human";
    startNames[RACE_ORC] = "Orc and Troll";
    startNames[RACE_DWARF] = "Dwarf and Gnome";
    startNames[RACE_NIGHTELF] = "Night Elf";
    startNames[RACE_UNDEAD] = "Undead";
    startNames[RACE_TAUREN] = "Tauren";
    startNames[RACE_GNOME] = "Dwarf and Gnome";
    startNames[RACE_TROLL] = "Orc and Troll";
    startNames[RACE_GOBLIN] = "Goblin";
    startNames[RACE_HIGH_ELF] = "High Elf";
#ifndef MANGOSBOT_ZERO
    startNames[RACE_BLOODELF] = "Blood elf";
    startNames[RACE_DRAENEI] = "Draenei";
#endif

    for (uint32 i = 0; i < MAX_RACES; i++)
    {
        for (uint32 j = 0; j < MAX_CLASSES; j++)
        {
            PlayerInfo const* info = sObjectMgr.GetPlayerInfo(i, j);

            if (!info)
                continue;

             WorldPosition pos(info->mapId, info->positionX, info->positionY, info->positionZ, info->orientation);

            std::string nodeName = startNames[i] + " start";

            sTravelNodeMap.addNode(pos, nodeName, true, true);

            break;
        }
    }
}

void TravelNodeMap::generateAreaTriggerNodes()
{
    //Entrance nodes

    for (uint32 i = 0; i < sAreaTriggerStore.GetNumRows(); i++)
    {
        AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(i);
        if (!atEntry)
            continue;

        AreaTrigger const* at = sObjectMgr.GetAreaTrigger(i);
        if (!at)
            continue;

        WorldPosition inPos = WorldPosition(atEntry->mapid, atEntry->x, atEntry->y, atEntry->z - 4.0f, 0);

        WorldPosition outPos = WorldPosition(at->target_mapId, at->target_X, at->target_Y, at->target_Z, at->target_Orientation);

        std::string nodeName;

        if (!outPos.isOverworld())
            nodeName = outPos.getAreaName(false) + " entrance";
        else if (!inPos.isOverworld())
            nodeName = inPos.getAreaName(false) + " exit";
        else
            nodeName = inPos.getAreaName(false) + " portal";

        sTravelNodeMap.addNode(inPos, nodeName, true, true);
    }

    //Exit nodes

    for (uint32 i = 0; i < sAreaTriggerStore.GetNumRows(); i++)
    {
        AreaTriggerEntry const* atEntry = sAreaTriggerStore.LookupEntry(i);
        if (!atEntry)
            continue;

        AreaTrigger const* at = sObjectMgr.GetAreaTrigger(i);
        if (!at)
            continue;

        WorldPosition inPos = WorldPosition(atEntry->mapid, atEntry->x, atEntry->y, atEntry->z - 4.0f, 0);

        WorldPosition outPos = WorldPosition(at->target_mapId, at->target_X, at->target_Y, at->target_Z, at->target_Orientation);

        std::string nodeName;

        if (!outPos.isOverworld())
            nodeName = outPos.getAreaName(false) + " entrance";
        else if (!inPos.isOverworld())
            nodeName = inPos.getAreaName(false) + " exit";
        else
            nodeName = inPos.getAreaName(false) + " portal";

        TravelNode* outNode = sTravelNodeMap.addNode(outPos, nodeName, true, true); //Exit side, portal exit.

        TravelNode* inNode = sTravelNodeMap.getNode(inPos, nullptr, 5.0f); //Entry side, portal center.

        //Portal link from area trigger to area trigger destination.
        if (outNode && inNode)
        {
            TravelNodePath travelPath(0.1f, 3.0f, (uint8)TravelNodePathType::areaTrigger, i, true);
            travelPath.setPath({ *inNode->getPosition(), *outNode->getPosition() });
            inNode->setPathTo(outNode, travelPath);
        }
    }
}

void TravelNodeMap::generatePortalNodes()
{
    //Static portals.
    for (auto goData : WorldPosition().getGameObjectsNear(0, 0))
    {
        GuidPosition go(goData);

        auto data = sGOStorage.LookupEntry<GameObjectInfo>(go.GetEntry());

        if (!data)
            continue;

        if (data->type != GAMEOBJECT_TYPE_SPELLCASTER)
            continue;

        const SpellEntry* pSpellInfo = sServerFacade.LookupSpellInfo(data->spellcaster.spellId);

        if(pSpellInfo->EffectTriggerSpell[0])
            pSpellInfo = sServerFacade.LookupSpellInfo(pSpellInfo->EffectTriggerSpell[0]);

        if (pSpellInfo->Effect[0] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[1] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[2] != SPELL_EFFECT_TELEPORT_UNITS)
            continue;

        SpellTargetPosition const* pos = sSpellMgr.GetSpellTargetPosition(pSpellInfo->Id);

        if (!pos)
            continue;

        WorldPosition inPos(go);
        WorldPosition outPos(pos);

        TravelNode* inNode = sTravelNodeMap.addNode(inPos, data->name, true, true);
        TravelNode* outNode = sTravelNodeMap.addNode(outPos, data->name, true, true);

        TravelNodePath travelPath(0.1f, 3.0f, (uint8)TravelNodePathType::staticPortal, go.GetEntry(), true);
        travelPath.setPath({ *inNode->getPosition(), *outNode->getPosition() });
        inNode->setPathTo(outNode, travelPath); 
    }

    //Portal spell destinations.
    for (uint32 i = 0; i < GetSpellStore()->GetMaxEntry(); ++i)
    {
        const SpellEntry* pSpellInfo = GetSpellStore()->LookupEntry<SpellEntry>(i);

        if (!pSpellInfo)
            continue;

        if (pSpellInfo->EffectTriggerSpell[0])
            pSpellInfo = sServerFacade.LookupSpellInfo(pSpellInfo->EffectTriggerSpell[0]);

        if (!pSpellInfo)
            continue;

        if (pSpellInfo->Effect[0] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[1] != SPELL_EFFECT_TELEPORT_UNITS && pSpellInfo->Effect[2] != SPELL_EFFECT_TELEPORT_UNITS)
            continue;

        SpellTargetPosition const* pos = sSpellMgr.GetSpellTargetPosition(pSpellInfo->Id);

        if (!pos)
            continue;

        WorldPosition outPos(pos);

        if (outPos.isOverworld() && outPos.currentHeight() > 0.5f && outPos.currentHeight() < 50.0f)
        {
            sLog.outError("%s adjusting height down from %f", pSpellInfo->SpellName[0], outPos.currentHeight());
            outPos.setZ(outPos.getZ() - outPos.currentHeight() + 0.5f);
        }

        TravelNode* destNode = sTravelNodeMap.addNode(outPos, pSpellInfo->SpellName[0], true, true);
    }
}

// TRAVEL_GRAPH_REPAIR_20261031 (G2a): ground point for a vessel stop within
// AiPlayerbot.TravelGraphRepair.DockRadius (TravelDockSnap.h).
static bool snapDockPoint(WorldPosition const& stop, WorldPosition& out)
{
    if (!sPlayerbotAIConfig.graphRepair.enabled)
        return false;

    float const radius = sPlayerbotAIConfig.graphRepair.dockRadius;
    loadNavTilesFor(stop.getMapId(), stop.getX() - radius, stop.getY() - radius, stop.getX() + radius, stop.getY() + radius);
    dtNavMeshQuery const* query = MMAP::MMapFactory::createOrGetMMapManager()->GetNavMeshQuery(stop.getMapId());

    TravelNav::Pt dock{};
    float dist = 0.0f;
    if (!TravelNav::SnapDock(query, TravelNav::Pt{ stop.getX(), stop.getY(), stop.getZ() }, radius, dock, dist))
        return false;

    out = WorldPosition(stop.getMapId(), dock.x, dock.y, dock.z, stop.getO());
    return true;
}

void TravelNodeMap::makeDockNode(TravelNode* node, WorldPosition pos, std::string dockName, uint32 transportEntry)
{
    pos.loadMapAndVMap(0);
    WorldPosition exitPos = pos;

    bool found = exitPos.ClosestCorrectPoint(20.0f, 1.0f, 0);

    // TRAVEL_GRAPH_REPAIR_20261031 (G2a): the 1 yd height window above only
    // finds a walkway that is level with the recorded stop. Ship stops lie on
    // the water and pier decks are higher, zeppelin stops hang ~17 yd above
    // their tower: then no dock was made and nothing was logged (Sparkwater,
    // Moonhoof). Search the ground near the stop as the repair pass does.
    if (!found)
        found = snapDockPoint(pos, exitPos);

    if (found)
    {
        TravelNode* exitNode = getNode(exitPos, nullptr, 1.0f);

        if (!exitNode) //Only add paths if we are adding a new node or 
        {
            exitNode = sTravelNodeMap.addNode(exitPos, node->getName() + dockName, true, false);

            //The path is part of the transport. pathObject used to be hardcoded to 0,
            //which left the dock hop unable to say which vehicle it meant: UseTransport
            //was then called with entry 0 and fell into getTransports(0), scanning every
            //gameobject spawn on the map instead of resolving the one vehicle. The Deeprun
            //Tram fails exactly there - the bot reaches the platform fine and only the last
            //step cannot decide which of the six cars to board.
            TravelNodePath travelPath(exitPos.distance(pos), 0.1f, (uint8)TravelNodePathType::transport, transportEntry, true);
            travelPath.setComplete(true);
            travelPath.setPath({ exitPos, pos });
            exitNode->setPathTo(node, travelPath, true);
            travelPath.setPath({ pos, exitPos });
            node->setPathTo(exitNode, travelPath, true);
            node->setLinked(true);
        }
    }
}

void TravelNodeMap::generateTransportNodes(std::set<uint32> const* onlyEntries)
{
    for (uint32 entry = 1; entry <= sGOStorage.GetLegacyMaxEntry(); ++entry) // TEMPLATE_RANGE_C1_20261025: legacy RNDBOT/shared range (not an organic limit)
    {        
        if (onlyEntries && !onlyEntries->count(entry))
            continue;

        auto data = sGOStorage.LookupEntry<GameObjectInfo>(entry);

        if (data && (data->type == GAMEOBJECT_TYPE_TRANSPORT || data->type == GAMEOBJECT_TYPE_MO_TRANSPORT))
        {
            if (data->displayId == 808) //Remove plunger
                continue;

            TransportAnimation const* animation = sTransportMgr.GetTransportAnimInfo(entry);

            uint32 pathId = data->moTransport.taxiPathId;
            float moveSpeed = data->moTransport.moveSpeed;
            if (pathId >= sTaxiPathNodesByPath.size())
                continue;

            TaxiPathNodeList const& path = sTaxiPathNodesByPath[pathId];

            std::vector<WorldPosition> ppath;
            TravelNode* prevNode = nullptr;

            //Elevators/Trams
            if (path.empty())
            {
                if (animation)
                {
                    TransportPathContainer aPath = animation->Path;
                    float timeStart;

                    for (auto& transport : WorldPosition().getGameObjectsNear(0, entry))
                    {
                        GuidPosition guidP(transport);
                        prevNode = nullptr;
                        WorldPosition basePos(guidP);
                        WorldPosition lPos = WorldPosition();

                        for (auto& p : aPath)
                        {
#ifndef MANGOSBOT_TWO
                            float dx = cos(basePos.getO()) * p.second->X - sin(basePos.getO()) * p.second->Y;
                            float dy = sin(basePos.getO()) * p.second->X + cos(basePos.getO()) * p.second->Y;
#else
                            float dx = -1 * p.second->X;
                            float dy = -1 * p.second->Y;
#endif

                            WorldPosition pos = WorldPosition(basePos.getMapId(), basePos.getX() + dx, basePos.getY() + dy, basePos.getZ() + p.second->Z, basePos.getO());

                            if (prevNode)
                            {
                                ppath.push_back(pos);
                            }

                            if (pos.distance(lPos) == 0)
                            {
                                TravelNode* node = sTravelNodeMap.addNode(pos, data->name, true, true, true, entry);

                                WorldPosition exitPos = pos;

                                if (data->displayId == 3831) //Subway
                                    exitPos.setZ(exitPos.getZ() - 10.0f);
                                if (data->displayId == 807) //Vator
                                    exitPos.setZ(exitPos.getZ() - 1.25f);
                                if (data->displayId == 455) //Undervator
                                    exitPos.setZ(exitPos.getZ() - 0.46f);

                                makeDockNode(node, exitPos, "entry", entry);

                                if (!prevNode)
                                {
                                    ppath.push_back(pos);
                                    timeStart = p.second->TimeSeg;
                                }
                                else
                                {
                                    float totalTime = (p.second->TimeSeg - timeStart) / 1000.0f;

                                    TravelNodePath travelPath(0.1f, totalTime, (uint8)TravelNodePathType::transport, entry, true);
                                    prevNode->setPathTo(node, travelPath);
                                    ppath.clear();
                                    ppath.push_back(pos);
                                    timeStart = p.second->TimeSeg;
                                }

                                prevNode = node;
                            }

                            lPos = pos;
                        }

                        if (prevNode)
                        {
                            for (auto& p : aPath)
                            {
#ifndef MANGOSBOT_TWO
                                float dx = cos(basePos.getO()) * p.second->X - sin(basePos.getO()) * p.second->Y;
                                float dy = sin(basePos.getO()) * p.second->X + cos(basePos.getO()) * p.second->Y;
#else
                                float dx = -1 * p.second->X;
                                float dy = -1 * p.second->Y;
#endif
                                WorldPosition pos = WorldPosition(basePos.getMapId(), basePos.getX() + dx, basePos.getY() + dy, basePos.getZ() + p.second->Z, basePos.getO());

                                ppath.push_back(pos);

                                if (pos.distance(lPos) == 0)
                                {
                                    TravelNode* node = sTravelNodeMap.addNode(pos, data->name, true, true, true, entry);

                                    WorldPosition exitPos = pos;

                                    if (data->displayId == 3831) //Subway
                                        exitPos.setZ(exitPos.getZ() - 10.0f);
                                    if (data->displayId == 807) //Vator
                                        exitPos.setZ(exitPos.getZ() - 1.24f);
                                    if (data->displayId == 455) //Undervator
                                        exitPos.setZ(exitPos.getZ() - 0.46f);

                                    makeDockNode(node, exitPos, "entry", entry);

                                    if (node != prevNode) {
                                        if (p.second->TimeSeg < timeStart)
                                            timeStart = 0;

                                        float totalTime = (p.second->TimeSeg - timeStart) / 1000.0f;

                                        TravelNodePath travelPath(0.1f, totalTime, (uint8)TravelNodePathType::transport, entry, true);
                                        travelPath.setPath(ppath);
                                        prevNode->setPathTo(node, travelPath);
                                        ppath.clear();
                                        ppath.push_back(pos);
                                        timeStart = p.second->TimeSeg;
                                    }
                                }

                                lPos = pos;
                            }
                        }

                        ppath.clear();
                    }
                }
            }
            else //Boats/Zepelins
            {
                //Loop over the path and connect stop locations.
                for (auto& p : path)
                {
                    WorldPosition pos = WorldPosition(p->mapid, p->x, p->y, p->z, 0);

                    if (prevNode)
                    {
                        ppath.push_back(pos);
                    }

                    if (p->delay > 0)
                    {
                        TravelNode* node = sTravelNodeMap.addNode(pos, data->name, true, true, true, entry);

                        WorldPosition exitPos = pos;

                        if (data->displayId == 3015)  //Boat
                            exitPos.setZ(exitPos.getZ() + 6.0f);
                        else if (data->displayId == 3031) //Zepelin
                            exitPos.setZ(exitPos.getZ() - 17.0f);
                        else if (data->displayId == 7087) //Moonspray
                            exitPos.setZ(exitPos.getZ() + 4.88f);

                        makeDockNode(node, exitPos, "dock", entry);

                        if (!prevNode)
                        {
                            ppath.push_back(pos);
                        }
                        else
                        {
                            TravelNodePath travelPath(0.1f, 0.0, (uint8)TravelNodePathType::transport, entry, true);
                            travelPath.setPathAndCost(ppath, moveSpeed);
                            prevNode->setPathTo(node, travelPath);
                            ppath.clear();
                            ppath.push_back(pos);
                        }

                        prevNode = node;
                    }
                }

                if (prevNode)
                {
                    //Continue from start until first stop and connect to end.
                    for (auto& p : path)
                    {
                        WorldPosition pos = WorldPosition(p->mapid, p->x, p->y, p->z, 0);

                        //if (data->displayId == 3015)
                        //    pos.setZ(pos.getZ() + 6.0f);
                        //else if (data->displayId == 3031)
                        //    pos.setZ(pos.getZ() - 17.0f);

                        ppath.push_back(pos);

                        if (p->delay > 0)
                        {
                            TravelNode* node = sTravelNodeMap.getNode(pos, NULL, 5.0f);

                            if (node != prevNode) {
                                TravelNodePath travelPath(0.1f, 0.0, (uint8)TravelNodePathType::transport, entry, true);
                                travelPath.setPathAndCost(ppath, moveSpeed);

                                prevNode->setPathTo(node, travelPath);
                            }
                        }
                    }
                }
                ppath.clear();
            }
        }
    }
}

uint32 TravelNodeMap::generateMissingTransportNodes()
{
    //Vessels already present in the graph, identified by the pathObject of their transport links.
    std::set<uint32> knownEntries;
    for (auto& node : getNodes())
        for (auto& [endNode, path] : *node->getLinks())
            if (path->getPathType() == TravelNodePathType::transport && path->getPathObject())
                knownEntries.insert(uint32(path->getPathObject()));

    //Only boats/zeppelins that are actually spawned. Templates that merely share a
    //TaxiPath with a real route (e.g. an unspawned leftover) must not create a
    //vessel bots would wait for forever.
    std::set<uint32> missing;
    if (auto result = WorldDatabase.Query("SELECT entry FROM transports"))
    {
        do
        {
            uint32 entry = result->Fetch()[0].GetUInt32();
            GameObjectInfo const* data = sGOStorage.LookupEntry<GameObjectInfo>(entry);
            if (!data || data->type != GAMEOBJECT_TYPE_MO_TRANSPORT)
                continue;
            if (knownEntries.count(entry))
                continue;
            uint32 pathId = data->moTransport.taxiPathId;
            if (pathId >= sTaxiPathNodesByPath.size() || sTaxiPathNodesByPath[pathId].empty())
            {
                sLog.outError("TravelNodes: transport %u (%s) has no usable TaxiPath %u, no travel nodes added.", entry, data->name.c_str(), pathId);
                continue;
            }
            missing.insert(entry);
        } while (result->NextRow());
        delete result;
    }

    if (missing.empty())
        return 0;

    for (uint32 entry : missing)
    {
        GameObjectInfo const* data = sGOStorage.LookupEntry<GameObjectInfo>(entry);
        sLog.outString("TravelNodes: transport %u (%s, path %u) missing from travel graph, generating.", entry, data->name.c_str(), data->moTransport.taxiPathId);
    }

    std::set<TravelNode*> before(m_nodes.begin(), m_nodes.end());

    LoadMaps();
    generateTransportNodes(&missing);

    std::vector<TravelNode*> added;
    std::set<uint32> touchedMaps;
    for (auto& node : getNodes())
    {
        if (before.count(node))
            continue;

        //A vessel node hangs in the air/water: never pathfind from it. Only its dock gets walk links.
        bool isVessel = node->isTransport() && node->getName().size() >= 4 && node->getName().compare(node->getName().size() - 4, 4, "dock") != 0;
        if (isVessel)
            node->setLinked(true);

        added.push_back(node);
        touchedMaps.insert(node->getMapId());
    }

    if (added.empty())
        return 0;

    //Walk links only from the new (unlinked) dock nodes; generateWalkPathMap skips linked start nodes.
    sTravelMgr.SetMobAvoidArea();
    for (uint32 mapId : touchedMaps)
        generateWalkPathMap(mapId, nullptr);

    //Prune redundant links, scoped to the new nodes (cropUselessLinks only removes links that involve the node itself).
    for (uint32 iteration = 0; iteration < 20; ++iteration)
    {
        bool removed = false;
        for (auto& node : added)
            if (node->cropUselessLinks())
                removed = true;
        if (!removed)
            break;
    }

    for (uint32 mapId : touchedMaps)
        for (auto& node : getNodes(WorldPosition(mapId, 1, 1)))
            node->clearRoutes();

    calculatePathCosts(); //Only computes uncalculated walk paths, i.e. the new ones.

    for (auto& node : added)
    {
        uint32 walkLinks = 0;
        for (auto& [endNode, path] : *node->getLinks())
            if (path->getPathType() == TravelNodePathType::walk)
                ++walkLinks;
        WorldPosition* pos = node->getPosition();
        sLog.outString("TravelNodes: added '%s' map %u (%.1f, %.1f, %.1f), %u walk link(s).",
            node->getName().c_str(), pos->getMapId(), pos->getX(), pos->getY(), pos->getZ(), walkLinks);
    }

    sLog.outString(">> Added %u travel node(s) for %u missing transport(s).", uint32(added.size()), uint32(missing.size()));
    return uint32(added.size());
}

void TravelNodeMap::generateZoneMeanNodes()
{
    //Zone means   
    for (auto& [entry, dests] :sTravelMgr.GetExploreLocs())
    {
        std::vector<WorldPosition*> points;
        for (auto& dest : dests)
        {
            for (auto p : dest->GetPoints())
                if (!p->isUnderWater())
                    points.push_back(p);

            if (points.empty())
                points = dest->GetPoints();
        }

        WorldPosition  pos = WorldPosition(points, WP_MEAN_CENTROID);

        TravelNode* node = sTravelNodeMap.addNode(pos, pos.getAreaName(), true, true, false);
    }
}

void TravelNodeMap::addManualNodes()
{
    TravelNode* node;
    node = sTravelNodeMap.addNode(WorldPosition(0, -10416.45f, -3832.53f, -36.92f), "c1-Sunken Temple", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -10408.70f, -3834.29f, -44.69f), "c2-Sunken Temple", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -10325.23f, -3865.86f, -44.45f), "c3-Sunken Temple", true, false);
    //otherNode = sTravelNodeMap.addNode(WorldPosition(0, -10319.19f, -3868.16f, -40.90f), "c4-Sunken temple", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(0, -11367.45f, 1617.10f, 71.22f), "c1-Deadmine exit", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -11367.12f, 1610.48f, 76.63f), "c2-Deadmine exit", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -11381.49f, 1584.11f, 82.10f), "c3-Deadmine exit", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -11379.64f, 1578.79f, 87.84f), "c4-Deadmine exit", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -11340.23f, 1571.61f, 94.44f), "c5-Deadmine exit", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(1, -3034.70f, 144.04f, 70.87f), "c-Tauren start", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(1, -1424.04f, 2945.01f, 134.54f), "c-Maraudon", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(1, 4158.01f, 877.60f, -20.68f), "c1-Blackfathom Deeps", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(1, 4156.60f, 909.89f, -20.97f), "c2-Blackfathom Deeps", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(1, 4157.46f, 916.44f, -17.40f), "c3-Blackfathom Deeps", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(1, -3626.39f, 917.37f, 150.13f), "c1-Dire Maul", true, false);
    TravelNode* otherNode;
    otherNode = sTravelNodeMap.addNode(WorldPosition(1, -3628.08f, 919.55f, 137.84f), "c2-Dire Maul", true, false);
    node->setPathTo(otherNode);

    node = sTravelNodeMap.addNode(WorldPosition(1, -588.53f, -2037.69f, 57.60f), "c1-Wailing Caverns", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(1, 7016.75f, -2153.84f, 595.09f), "c1-Timbermaw Hold", true, false);

#ifndef MANGOSBOT_ZERO
    node = sTravelNodeMap.addNode(WorldPosition(530, 571.10f, 6938.97f, -16.81f), "c1-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 571.10f, 6938.97f, -15.20f), "c2-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 651.07f, 6865.37f, -82.34f), "c3-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 607.17f, 6908.68f, -49.20f), "c4-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 574.68f, 6942.93f, -37.72f), "c5-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 723.74f, 6865.78f, -74.10f), "c6-Coilfang", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(530, 731.57f, 6866.01f, -70.47f), "c7-Coilfang", true, false);
#endif

#ifdef MANGOSBOT_TWO
    //Teleport doodah
    node = sTravelNodeMap.addNode(WorldPosition(0, -7502.20f, -1152.98f, 269.55f), "c1-Blackrock Mountain", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(0, -7591.31f, -1114.44f, 249.91f), "c2-Blackrock Mountain", true, false);

    node = sTravelNodeMap.addNode(WorldPosition(609, 2390.02f, -5640.91f, 377.09f), "c1-Ebon Hold", true, false);
    otherNode = sTravelNodeMap.addNode(WorldPosition(609, 2383.65f, -5645.20f, 420.77f), "c2-Ebon Hold", true, false);

    TravelNodePath travelPath(0.1f, 3.0f, (uint8)TravelNodePathType::areaTrigger, 0, true);
    travelPath.setPath({*node->getPosition(), *otherNode->getPosition()});
    node->setPathTo(otherNode, travelPath);
    travelPath.setPath({*otherNode->getPosition(), *node->getPosition()});
    otherNode->setPathTo(node, travelPath);

    //Scourge gryphons.
    //These use HandleSpellClick
    node = sTravelNodeMap.addNode(WorldPosition(609, 2325.03f, -5659.60f, 382.24f), "c3-Ebon Hold", true, false, false, 29488);
    otherNode = sTravelNodeMap.addNode(WorldPosition(609, 2409.09f, -5722.37f, 154.00f), "c3-Scarlet Enclave", true, false, false, 29501);

    travelPath = TravelNodePath(0.1f, 3.0f, (uint8)TravelNodePathType::flightPath, 29488, true);
    travelPath.setPath({*node->getPosition(), *otherNode->getPosition()});
    node->setPathTo(otherNode, travelPath);
    travelPath = TravelNodePath(0.1f, 3.0f, (uint8)TravelNodePathType::flightPath, 29501, true);
    travelPath.setPath({*otherNode->getPosition(), *node->getPosition()});
    otherNode->setPathTo(node, travelPath);

    node = sTravelNodeMap.addNode(WorldPosition(609, 2348.58f, -5695.35f, 382.24f), "c4-Ebon Hold", true, false, false, 29488);
    otherNode = sTravelNodeMap.addNode(WorldPosition(609, 2402.86f, -5727.03f, 154.00f), "c4-Scarlet Enclave", true, false, false, 29501);

    travelPath = TravelNodePath(0.1f, 3.0f, (uint8)TravelNodePathType::flightPath, 29488, true);
    travelPath.setPath({*node->getPosition(), *otherNode->getPosition()});
    node->setPathTo(otherNode, travelPath);
    travelPath = TravelNodePath(0.1f, 3.0f, (uint8)TravelNodePathType::flightPath, 29501, true);
    travelPath.setPath({*otherNode->getPosition(), *node->getPosition()});
    otherNode->setPathTo(node, travelPath);

    node = sTravelNodeMap.addNode(WorldPosition(609, 2528.22f, -5580.44f, 162.02f), "c1-The Noxious Pass", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(609, 2538.35f, -5573.05f, 162.46f), "c2-The Noxious Pass", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(609, 2546.61f, -5563.89f, 162.88f), "c3-The Noxious Pass", true, false);
    node = sTravelNodeMap.addNode(WorldPosition(609, 2563.52f, -5547.79f, 163.27f), "c4-The Noxious Pass", true, false);
#endif
}

void TravelNodeMap::generateNodes()
{
    sLog.outString("-Generating Start nodes");
    generateStartNodes();
    sLog.outString("-Generating npc nodes");
    generateNpcNodes();
    sLog.outString("-Generating area trigger nodes");
    generateAreaTriggerNodes();
    sLog.outString("-Generating transport nodes");
    generateTransportNodes();
    sLog.outString("-Generating zone mean nodes");
    generateZoneMeanNodes();
    sLog.outString("-Generating static portal nodes");
    generatePortalNodes();
    sLog.outString("-Adding manually defined nodes");
    addManualNodes();
}

void TravelNodeMap::generateWalkPathMap(uint32 mapId, BarGoLink* bar)
{
    for (auto& startNode : sTravelNodeMap.getNodes(WorldPosition(mapId, 1, 1)))
    {
        if (bar)
        {
            m_nMapMtx.lock();
            bar->step();
            m_nMapMtx.unlock();
        }

        if (startNode->isLinked())
            continue;
        
        for (auto& endNode : sTravelNodeMap.getNodes(*startNode->getPosition(), 2000.0f))
        {
            if (endNode->isTransport() && endNode->isLinked())
                continue;

            if (startNode == endNode)
                continue;

            if (startNode->hasCompletePathTo(endNode))
                continue;

            if (startNode->getMapId() != endNode->getMapId())
                continue;

            startNode->buildPath(endNode, nullptr, false);
        }

        startNode->setLinked(true);
    }
}

void TravelNodeMap::generateWalkPaths()
{
    //Pathfinder
    std::vector<WorldPosition> ppath;

    std::map<uint32, bool> nodeMaps;

    uint32 nodes = 0;

    for (auto& startNode : sTravelNodeMap.getNodes())
    {
        nodes++;
        nodeMaps[startNode->getMapId()] = true;
    }

    BarGoLink bar(nodes);

    std::vector<std::future<void>> calculations;

    for (auto& map : nodeMaps)
    {
        uint32 mapId = map.first;
        calculations.push_back(std::async([this,mapId, &bar] { generateWalkPathMap(mapId, &bar); }));
    }

    for (uint32 i = 0; i < calculations.size(); i++)
    {
        calculations[i].wait();
    }

    sLog.outString(">> Generated paths for " SIZEFMTD " nodes.", sTravelNodeMap.getNodes().size());
}

void TravelNodeMap::generateHelperNodes(uint32 mapId, BarGoLink* bar)
{
    std::vector<TravelNode*> startNodes = getNodes(WorldPosition(mapId, 1, 1));

    std::vector<std::pair<WorldPosition, std::string>> places_to_reach;

    //Find all places we might want to reach.
    for (auto& node : startNodes)
    {
        if (node->isTransport())
            continue;

        if (node->getAreaTriggerId())
            continue;

        if (node->getRouteSize() > 1000)
            continue;

        places_to_reach.push_back(make_pair(GuidPosition(0, *node->getPosition()), node->getName()));
    }

    if (places_to_reach.empty() || startNodes.empty())
        return;

    for (auto& pos : places_to_reach)
    {
        std::vector<TravelNode*> startNodes = getNodes(WorldPosition(mapId, 1, 1));
        //Find closest 5 nodes.
        std::partial_sort(startNodes.begin(), startNodes.begin() + std::min(int(startNodes.size()), 5), startNodes.end(), [pos](TravelNode* i, TravelNode* j) {return i->fDist(pos.first) < j->fDist(pos.first); });

        bool found = false;

        for (uint8 i = 0; i < std::min(int(startNodes.size()), 5); i++)
        {
            TravelNode* node = startNodes[i];

            if (node->isTransport())
                continue;

            if (node->getAreaTriggerId())
                continue;

            if (node->getPosition()->canPathTo(pos.first, nullptr))
                continue;

            TravelNode* otherNode = getNode(pos.first, nullptr, 1.0f);

            if (otherNode && node->hasLinkTo(otherNode))
                continue;

            for (auto& path : *node->getPaths())
            {
                WorldPosition prevPoint;
                for (auto& ppoint : path.second.getPath())
                {
                    if (prevPoint && ppoint.sqDistance2d(prevPoint) < 100.0f)
                        continue;

                    prevPoint = ppoint;

                    if (!ppoint.canPathTo(pos.first, nullptr))
                        continue;

                    std::string name = node->getName() + " to " + pos.second;
                    sTravelNodeMap.addNode(ppoint, name, false, true);
                    found = true;

                    break;
                }

                if (found)
                    break;
            }

            if (found)
            {
                sTravelNodeMap.generateWalkPathMap(mapId, nullptr);
                break;
            }
        }

        if (!found) {
            std::string name = pos.second;
            sTravelNodeMap.addNode(pos.first, name, false, true);
        }

        m_nMapMtx.lock();
        bar->step();
        m_nMapMtx.unlock();
    }

    for (auto& node : startNodes)
    {
        if (!node->isTransport())
            node->setLinked(false);
    }

    sTravelNodeMap.generateWalkPathMap(mapId, nullptr);
}

void TravelNodeMap::generateHelperNodes()
{
    //Pathfinder
    std::vector<WorldPosition> ppath;

    std::map<uint32, bool> nodeMaps;

    uint32 old = sTravelNodeMap.getNodes().size();

    {
        BarGoLink bar(old);

        for (auto& startNode : sTravelNodeMap.getNodes())
        {
            bar.step();
            nodeMaps[startNode->getMapId()] = true;
        }
    }


    if (sTravelNodeMap.getNodes().size() > old)
    {
        sLog.outString("-Calculating walkable paths for %d new nodes.", uint32(sTravelNodeMap.getNodes().size() - old));
        generateWalkPaths();
    }

    uint32 places_to_reach = 0;

    for (auto& map : nodeMaps)
    {
        std::vector<TravelNode*> startNodes = getNodes(WorldPosition(map.first, 1, 1));
        //Find all places we might want to reach.
        for (auto& node : startNodes)
        {
            if (node->isTransport())
                continue;

            if (node->getAreaTriggerId())
                continue;

            if (node->getRouteSize() > 1000)
                continue;

            places_to_reach++;
        }
    }

    sLog.outString("-Finding new nodes to reach %d nodes that can currently not be properly reached.", places_to_reach);

    BarGoLink bar(places_to_reach);

    std::vector<std::future<void>> calculations;

    for (auto& map : nodeMaps)
    {
        uint32 mapId = map.first;
        calculations.push_back(std::async([this, mapId, &bar] { generateHelperNodes(mapId, &bar); }));
    }

    for (uint32 i = 0; i < calculations.size(); i++)
    {
        calculations[i].wait();
    }

    sLog.outString(">> Generated " SIZEFMTD " helpdernodes.", sTravelNodeMap.getNodes().size()-old);
}

void TravelNodeMap::generateTaxiPaths(std::set<uint32> const* onlyPaths)
{
    uint32 generated = 0;
    uint32 correctedIds = 0;
    uint32 incomplete = 0;
    for (uint32 i = 0; i < sTaxiPathStore.GetNumRows(); ++i)
    {
        TaxiPathEntry const* taxiPath = sTaxiPathStore.LookupEntry(i);

        if (!taxiPath)
            continue;

        // GOBLIN_GOSSIP_TAXI_20261022: restricted pass (nullptr: every path, as before).
        if (onlyPaths && !onlyPaths->count(taxiPath->ID))
            continue;

        TaxiNodesEntry const* startTaxiNode = sTaxiNodesStore.LookupEntry(taxiPath->from);

        if (!startTaxiNode)
            continue;

        TaxiNodesEntry const* endTaxiNode = sTaxiNodesStore.LookupEntry(taxiPath->to);

        if (!endTaxiNode)
            continue;

        WorldPosition startPos(startTaxiNode->map_id, startTaxiNode->x, startTaxiNode->y, startTaxiNode->z);
        WorldPosition endPos(endTaxiNode->map_id, endTaxiNode->x, endTaxiNode->y, endTaxiNode->z);

        TravelNode* startNode = sTravelNodeMap.getNode(startPos, nullptr, 15.0f);
        TravelNode* endNode = sTravelNodeMap.getNode(endPos, nullptr, 15.0f);

        if (!startNode || !endNode || startNode == endNode)
            continue;

        // DBC path indexes can be sparse. Never dereference a missing point
        // when refreshing a loaded graph (or generating one for the first time).
        if (taxiPath->ID >= sTaxiPathNodesByPath.size())
        {
            ++incomplete;
            continue;
        }
        TaxiPathNodeList const& nodes = sTaxiPathNodesByPath[taxiPath->ID];
        if (nodes.empty() || std::any_of(nodes.begin(), nodes.end(),
            [](TaxiPathNodePtr const& node) { return !node.i_ptr; }))
        {
            ++incomplete;
            continue;
        }

        std::vector<WorldPosition> ppath;

        if (startNode->fDist(WorldPosition(nodes.front()->mapid, nodes.front()->x, nodes.front()->y, nodes.front()->z, 0.0)) > 0.1f)
            ppath.push_back(*startNode->getPosition());

        for (auto& n : nodes)
            ppath.push_back(WorldPosition(n->mapid, n->x, n->y, n->z, 0.0));

        if (endNode->fDist(ppath.back()) > 0.1f)
            ppath.push_back(*endNode->getPosition());

        if (startNode->hasPathTo(endNode))
        {
            TravelNodePath* cached = startNode->getPathTo(endNode);
            if (cached->getPathType() == TravelNodePathType::flightPath &&
                cached->getPathObject() != taxiPath->ID)
                ++correctedIds;
        }

        TravelNodePath travelPath(0.1f, 0.0f, (uint8)TravelNodePathType::flightPath, taxiPath->ID, true);
        travelPath.setPathAndCost(ppath, PLAYERBOT_TAXI_ROUTE_DIVISOR);

        startNode->setPathTo(endNode, travelPath);
        ++generated;
    }
    sLog.outString(">> Refreshed %u bot taxi links from native data (%u corrected cached IDs, %u incomplete paths skipped).",
        generated, correctedIds, incomplete);
}

// GOBLIN_GOSSIP_TAXI_20261022 (GossipTaxiRoutes.h).
// ISLAND_EXIT_TAXI_N3_20261025: surface under a runtime gossip flight node
// (terrain only, no map instance needed at load). See gossip_taxi::SnapNodeZ.
static float GossipTaxiNodeSurfaceZ(WorldPosition const& pos)
{
    TerrainInfo const* terrain = pos.getTerrain();
    if (!terrain)
        return pos.getZ();

    float const ground = terrain->GetHeightStatic(pos.getX(), pos.getY(), pos.getZ(), true, gossip_taxi::NODE_MATCH_RANGE + 5.0f);
    float const water = terrain->GetWaterLevel(pos.getX(), pos.getY(), pos.getZ());
    return gossip_taxi::SnapNodeZ(pos.getZ(), ground, water);
}

uint32 TravelNodeMap::generateGossipTaxiNodes()
{
    std::set<uint32> paths;
    uint32 nodesAdded = 0;
    std::vector<TravelNode*> runtimeNodes; // ISLAND_EXIT_TAXI_N3_20261025
    // SPARKWATER_WALK_N3B_20261025: every gossip flight endpoint (node, taxi node id).
    std::vector<std::pair<TravelNode*, uint32>> endpoints;

    for (gossip_taxi::Route const& route : gossip_taxi::ROUTES)
    {
        TaxiPathEntry const* taxiPath = sTaxiPathStore.LookupEntry(route.taxiPathId);
        TaxiNodesEntry const* from = taxiPath ? sTaxiNodesStore.LookupEntry(taxiPath->from) : nullptr;
        TaxiNodesEntry const* to = taxiPath ? sTaxiNodesStore.LookupEntry(taxiPath->to) : nullptr;
        if (!taxiPath || !from || !to)
        {
            sLog.outError("GossipTaxi: TaxiPath %u (%s) or one of its taxi nodes is missing; no travel nodes added.", route.taxiPathId, route.name);
            continue;
        }

        for (TaxiNodesEntry const* taxiNode : { from, to })
        {
            WorldPosition const pos(taxiNode->map_id, taxiNode->x, taxiNode->y, taxiNode->z);
            TravelNode* node = getNode(pos, nullptr, gossip_taxi::NODE_MATCH_RANGE);
            if (!node)
            {
                std::string const name = !taxiNode->name[0].empty() ? taxiNode->name[0] : std::string("gossip flight");
                // Important (kept by node cleanups), no duplicate check beyond the
                // range test above. Linked: the generic walk-path generation skips
                // it; a bot reaches it with the normal start/end path of getRoute.
                // ISLAND_EXIT_TAXI_N3_20261025: on the surface below the taxi node
                // (still within NODE_MATCH_RANGE of it). SPARKWATER_WALK_N3B_20261025:
                // such a node has no walk links; that is logged below.
                WorldPosition nodePos = pos;
                nodePos.setZ(GossipTaxiNodeSurfaceZ(pos));
                node = addNode(nodePos, name + " (gossip flight)", true, false);
                node->setLinked(true);
                ++nodesAdded;
                runtimeNodes.push_back(node);
                if (nodePos.getZ() != pos.getZ())
                    sLog.outString("GossipTaxi: node '%s' z %.2f -> %.2f (surface).", node->getName().c_str(), pos.getZ(), nodePos.getZ());
            }
            m_gossipTaxiNodes.insert(node);
            endpoints.push_back(std::make_pair(node, taxiNode->ID)); // SPARKWATER_WALK_N3B_20261025
        }

        paths.insert(route.taxiPathId);
    }

    if (paths.empty())
        return 0;

    generateTaxiPaths(&paths);

    // SPARKWATER_WALK_N3B_20261025 (GossipTaxiRoutes.h): no pathfinding at load.
    // The former ISLAND_EXIT_TAXI_N3 loop (buildPath without a unit) never made
    // a link in this core and is removed. Walk links of an endpoint come only
    // from the stored graph ('(organic walk)' nodes with precomputed paths).
    // Each endpoint is checked once here and a missing link is explained.
    uint32 walkLinksOut = 0, walkLinksIn = 0, walkProblems = 0;
    std::set<TravelNode*> checkedEndpoints;
    for (auto const& endpoint : endpoints)
    {
        TravelNode* node = endpoint.first;
        if (!checkedEndpoints.insert(node).second)
            continue;

        uint32 nodeOut = 0, nodeIn = 0;
        for (auto const& link : *node->getLinks())
            if (link.second && link.second->getPathType() == TravelNodePathType::walk)
                ++nodeOut;

        for (TravelNode* other : m_map_nodes[node->getMapId()])
        {
            if (other == node)
                continue;
            auto const in = other->getLinks()->find(node);
            if (in != other->getLinks()->end() && in->second && in->second->getPathType() == TravelNodePathType::walk)
                ++nodeIn;
        }

        walkLinksOut += nodeOut;
        walkLinksIn += nodeIn;

        bool const runtimeNode = std::find(runtimeNodes.begin(), runtimeNodes.end(), node) != runtimeNodes.end();
        char const* problem = gossip_taxi::EndpointWalkProblem(runtimeNode, nodeOut, nodeIn);
        if (!problem)
        {
            sLog.outString("GossipTaxi: endpoint '%s' (taxi node %u): %u walk link(s) out, %u in%s.", node->getName().c_str(),
                endpoint.second, nodeOut, nodeIn, isOrganicOnlyNode(node) ? ", organic TESTBOTs only" : "");
            continue;
        }

        ++walkProblems;
        TravelNode* nearest = nullptr;
        for (TravelNode* other : getNodes(*node->getPosition(), gossip_taxi::DIAG_NEAREST_RANGE))
        {
            if (other != node && !isGossipTaxiNode(other))
            {
                nearest = other;
                break;
            }
        }

        if (nearest)
            sLog.outError("GossipTaxi: endpoint '%s' (taxi node %u, map %u %.1f %.1f %.1f): %u walk link(s) out, %u in: %s. Nearest travel node '%s' at %.1f yd.",
                node->getName().c_str(), endpoint.second, node->getMapId(), node->getPosition()->getX(), node->getPosition()->getY(), node->getPosition()->getZ(),
                nodeOut, nodeIn, problem, nearest->getName().c_str(), node->getDistance(nearest));
        else
            sLog.outError("GossipTaxi: endpoint '%s' (taxi node %u, map %u %.1f %.1f %.1f): %u walk link(s) out, %u in: %s. No travel node within %.0f yd.",
                node->getName().c_str(), endpoint.second, node->getMapId(), node->getPosition()->getX(), node->getPosition()->getY(), node->getPosition()->getZ(),
                nodeOut, nodeIn, problem, gossip_taxi::DIAG_NEAREST_RANGE);
    }

    uint32 links = 0;
    for (uint32 pathId : paths)
    {
        TaxiPathEntry const* taxiPath = sTaxiPathStore.LookupEntry(pathId);
        TaxiNodesEntry const* from = sTaxiNodesStore.LookupEntry(taxiPath->from);
        TaxiNodesEntry const* to = sTaxiNodesStore.LookupEntry(taxiPath->to);
        TravelNode* startNode = getNode(WorldPosition(from->map_id, from->x, from->y, from->z), nullptr, gossip_taxi::NODE_MATCH_RANGE);
        TravelNode* endNode = getNode(WorldPosition(to->map_id, to->x, to->y, to->z), nullptr, gossip_taxi::NODE_MATCH_RANGE);
        // SPARKWATER_WALK_N3B_20261025: the link is looked up without creating
        // a path entry, and a missing link names its reason.
        auto const link = startNode && endNode ? startNode->getLinks()->find(endNode) : std::unordered_map<TravelNode*, TravelNodePath*>::iterator();
        bool const hasLink = startNode && endNode && link != startNode->getLinks()->end() && link->second;
        bool const isFlight = hasLink && link->second->getPathType() == TravelNodePathType::flightPath;
        bool const rightPath = isFlight && link->second->getPathObject() == pathId;
        char const* problem = gossip_taxi::FlightLinkProblem(startNode != nullptr, endNode != nullptr, startNode && startNode == endNode, hasLink, isFlight, rightPath);
        if (!problem)
        {
            ++links;
            sLog.outString("GossipTaxi: TaxiPath %u %s -> %s: flight link ready (organic TESTBOTs only).", pathId,
                startNode->getName().c_str(), endNode->getName().c_str());
        }
        else
            sLog.outError("GossipTaxi: TaxiPath %u %s -> %s: NO LINK: %s.", pathId,
                startNode ? startNode->getName().c_str() : "?", endNode ? endNode->getName().c_str() : "?", problem);
    }

    sLog.outString(">> GossipTaxi: %u node(s) added, %u of %u gossip flight link(s) ready, endpoint walk links %u out / %u in, %u endpoint(s) without walk access.",
        nodesAdded, links, uint32(paths.size()), walkLinksOut, walkLinksIn, walkProblems);
    return links;
}

void TravelNodeMap::removeLowNodes()
{
    std::vector<TravelNode*> goodNodes;
    std::vector<TravelNode*> remNodes;
    for (auto& node : sTravelNodeMap.getNodes())
    {
        if (!node->getPosition()->isOverworld())
            continue;

        if (std::find(goodNodes.begin(), goodNodes.end(), node) != goodNodes.end())
            continue;

        if (std::find(remNodes.begin(), remNodes.end(), node) != remNodes.end())
            continue;

        std::vector<TravelNode*> nodes = node->getNodeMap(true);

        if (nodes.size() < 5)
            remNodes.insert(remNodes.end(), nodes.begin(), nodes.end());
        else
            goodNodes.insert(goodNodes.end(), nodes.begin(), nodes.end());
    }

    for (auto& node : remNodes)
        sTravelNodeMap.removeNode(node);

    sLog.outString("-Removed %d nodes had below 5 connections to other nodes.", (uint32)remNodes.size());
}

void TravelNodeMap::removeUselessPathMap(uint32 mapId)
{
    //Clean up node links
    for (auto& startNode : sTravelNodeMap.getNodes(WorldPosition(mapId, 1, 1)))
    {
        for (auto& path : *startNode->getPaths())
            if (path.second.getComplete() && startNode->hasLinkTo(path.first))
                MANGOS_ASSERT(true);
    }
    uint32 it = 0, rem = 0;
    while (true)
    {
        uint32 rem = 0;
        //Clean up node links
        for (auto& startNode : sTravelNodeMap.getNodes(WorldPosition(mapId, 1, 1)))
        {
            if (startNode->cropUselessLinks())
                rem++;
        }

        for (auto& startNode : sTravelNodeMap.getNodes(WorldPosition(mapId, 1, 1)))
        {
            startNode->clearRoutes();
        }

        if (!rem)
            break;

        hasToSave = true;

        it++;

        sLog.outDetail("MapId %d Iteration %d, removed %d", mapId, it, rem);
    }
}

void TravelNodeMap::removeUselessPaths()
{
    //Pathfinder
    std::vector<WorldPosition> ppath;

    std::map<uint32, bool> nodeMaps;

    for (auto& startNode : sTravelNodeMap.getNodes())
    {
        nodeMaps[startNode->getMapId()] = true;
    }

    std::vector<std::future<void>> calculations;

    BarGoLink bar(nodeMaps.size());
    for (auto& map : nodeMaps)
    {
        uint32 mapId = map.first;
        calculations.push_back(std::async([this, mapId] { removeUselessPathMap(mapId); }));
        bar.step();
    }

    BarGoLink bar2(calculations.size());
    for (uint32 i = 0; i < calculations.size(); i++)
    {
        calculations[i].wait();
        bar2.step();
    }
}

void TravelNodeMap::calculatePathCosts()
{   
    BarGoLink bar(sTravelNodeMap.getNodes().size());

    std::vector<std::future<void>> calculations;

    for (auto& startNode : sTravelNodeMap.getNodes())
    {
        bar.step();

        for (auto& path : *startNode->getLinks())
        {
            TravelNodePath* nodePath = path.second;

            if (path.second->getPathType() != TravelNodePathType::walk)
                continue;

            if (nodePath->getCalculated())
                continue;

            calculations.push_back(std::async([nodePath] {nodePath->calculateCost(); }));
        }
    }

    BarGoLink bar2(calculations.size());
    for (uint32 i = 0; i < calculations.size(); i++)
    {
        bar2.step();
        calculations[i].wait();
    }

    sLog.outString(">> Calculated cost for " SIZEFMTD " paths.", calculations.size());

    if (calculations.size()) //Repeat until we have all paths calculated.
        calculatePathCosts();
}

void TravelNodeMap::generatePaths(bool helpers)
{
    sTravelMgr.SetMobAvoidArea();

    sLog.outString("-Calculating walkable paths");
    generateWalkPaths();

    if (helpers)
    {
        sLog.outString("-Generating helper nodes");
        generateHelperNodes();
    }

    sLog.outString("-Removing useless nodes");
    removeLowNodes();
    sLog.outString("-Removing useless paths");
    removeUselessPaths();

    printMap();

    sLog.outString("-Calculating path costs");
    calculatePathCosts();
    sLog.outString("-Generating taxi paths");
    generateTaxiPaths();
}

void TravelNodeMap::generateAll()
{
    // TRAVEL_GRAPH_REPAIR_20261031 (G1): unit-less graph paths use the navmesh
    // builder for the whole generation and repair below.
    struct NavGraphBuildScope
    {
        std::atomic<bool>& flag;
        explicit NavGraphBuildScope(std::atomic<bool>& f) : flag(f) { flag.store(sPlayerbotAIConfig.graphRepair.enabled); }
        ~NavGraphBuildScope() { flag.store(false); }
    } navGraphBuild(m_navGraphBuild);

    if (hasToGen || hasToFullGen)
        LoadMaps();

    if (hasToFullGen)
        generateNodes();

    sLog.outString("-Calculating mapoffset");
    calcMapOffset();

    sLog.outString("-Generating maptransfers");
    sTravelMgr.LoadMapTransfers();

    if (hasToGen || hasToFullGen)
    {
        generatePaths(false);
        hasToGen = false;
        hasToFullGen = false;
        hasToSave = true;
    }
    else
    {
        // The bundled graph predates custom (Turtle) boats/zeppelins. Add only the
        // spawned ones that have no transport link yet; marks the store for saving
        // when something was added, otherwise this is a no-op.
        if (generateMissingTransportNodes())
            hasToSave = true;

        // The bundled graph can use flight IDs from a different DBC layout.
        // Refresh native IDs AND geometry before coverage/route queries, not
        // only when generating walking paths. This does not dirty the SQL cache
        // or reset bots; the small native flight pass runs once per startup.
        generateTaxiPaths();
    }

    // TRAVEL_GRAPH_REPAIR_20261031 (G2): docks without walk links, vessel stops
    // without a dock, and continents areas without any travel node. Runs after
    // every generation step, so a regenerated graph is repaired the same way.
    repairTravelGraph();

    // GOBLIN_GOSSIP_TAXI_20261022: after every generation step (a full
    // regeneration's node cleanup cannot remove them), before the coverage.
    generateGossipTaxiNodes();

    // TRAVEL_GRAPH_CONNECT_20261101 (G2d): coverage nodes in the main network both ways, or dropped.
    connectCoverageNodes();

    // TRAVEL_GRAPH_REPAIR_20261031 (R1): danger of every link, once, read-only afterwards.
    computeRouteSafety();

    sLog.outString("-Calculating coverage"); //This prevents crashes when bots from multiple maps try to calculate this on the fly.
    for (auto& node : getNodes())
        node->hasRouteTo(node);
}

void TravelNodeMap::printMap()
{
    if (!sPlayerbotAIConfig.hasLog("travelNodes.csv") && !sPlayerbotAIConfig.hasLog("travelPaths.csv"))
        return;

    printf("\r [Qgis] \r\x3D");
    fflush(stdout);

    sPlayerbotAIConfig.openLog("travelNodes.csv", "w");
    sPlayerbotAIConfig.openLog("travelPaths.csv", "w");

    std::vector<TravelNode*> anodes = getNodes();

    uint32 nr = 0;

    for (auto& node : anodes)
    {
        node->print(hasToSave);
    }
}

void TravelNodeMap::printNodeStore()
{
    std::string nodeStore = "TravelNodeStore.h";

    if (!sPlayerbotAIConfig.hasLog(nodeStore))
        return;

    printf("\r [Map] \r\x3D");
    fflush(stdout);

    sPlayerbotAIConfig.openLog(nodeStore, "w");

    std::unordered_map<TravelNode*, uint32> saveNodes;

    std::vector<TravelNode*> anodes = getNodes();

    sPlayerbotAIConfig.log(nodeStore, "#pragma once");
    sPlayerbotAIConfig.log(nodeStore, "#include \"TravelMgr.h\"");
    sPlayerbotAIConfig.log(nodeStore, "namespace ai");
    sPlayerbotAIConfig.log(nodeStore, "    {");
    sPlayerbotAIConfig.log(nodeStore, "    class TravelNodeStore");
    sPlayerbotAIConfig.log(nodeStore, "    {");
    sPlayerbotAIConfig.log(nodeStore, "    public:");
    sPlayerbotAIConfig.log(nodeStore, "    static void loadNodes()");
    sPlayerbotAIConfig.log(nodeStore, "    {");
    sPlayerbotAIConfig.logf(nodeStore, "        TravelNode** nodes = new TravelNode*[%d];", (int)anodes.size());

    for (uint32 i = 0; i < anodes.size(); i++)
    {
        TravelNode* node = anodes[i];

        std::ostringstream out;

        std::string name = node->getName();
        name.erase(remove(name.begin(), name.end(), '\"'), name.end());

        //        struct addNode {uint32 node; WorldPosition point; std::string name; bool isPortal; bool isTransport; uint32 transportId; };
        out << std::fixed << std::setprecision(2) << "        addNodes.push_back(addNode{" << i << ",";
        out << "WorldPosition(" << node->getMapId() << ", " << node->getX() << "f, " << node->getY() << "f, " << node->getZ() << "f, " << node->getO() << "f),";
        out << "\"" << name << "\"";
        if (node->isTransport())
            out << "," << (node->isTransport() ? "true" : "false") << "," << node->getTransportId();
        out << "});";

        /*
                out << std::fixed << std::setprecision(2) << "        nodes[" << i << "] = sTravelNodeMap.addNode(&WorldPosition(" << node->getMapId() << "," << node->getX() << "f," << node->getY() << "f," << node->getZ() << "f,"<< node->getO() <<"f), \""
                    << name << "\", " << (node->isImportant() ? "true" : "false") << ", true";
                if (node->isTransport())
                    out << "," << (node->isTransport() ? "true" : "false") << "," << node->getTransportId();

                out << ");";
                */
        sPlayerbotAIConfig.log(nodeStore, out.str().c_str());

        saveNodes.insert(std::make_pair(node, i));
    }

    for (uint32 i = 0; i < anodes.size(); i++)
    {
        TravelNode* node = anodes[i];

        for (auto& Link : *node->getLinks())
        {
            std::ostringstream out;

            //        struct linkNode { uint32 node1; uint32 node2; float distance; float extraCost; bool isPortal; bool isTransport; uint32 maxLevelMob; uint32 maxLevelAlliance; uint32 maxLevelHorde; float swimDistance; };

            out << std::fixed << std::setprecision(2) << "        linkNodes3.push_back(linkNode3{" << i << "," << saveNodes.find(Link.first)->second << ",";
            out << Link.second->print() << "});";

            //out << std::fixed << std::setprecision(1) << "        nodes[" << i << "]->setPathTo(nodes[" << saveNodes.find(Link.first)->second << "],TravelNodePath(";
            //out << Link.second->print() << "), true);";
            sPlayerbotAIConfig.log(nodeStore, out.str().c_str());
        }
    }

    sPlayerbotAIConfig.log(nodeStore, "	}");
    sPlayerbotAIConfig.log(nodeStore, "};");
    sPlayerbotAIConfig.log(nodeStore, "}");

    printf("\r [Done] \r\x3D");
    fflush(stdout);
}

void TravelNodeMap::saveNodeStore(bool force)
{
    if (!hasToSave && !force)
        return;

    hasToSave = false;

    WorldDatabase.BeginTransaction();

    WorldDatabase.PExecute("DELETE FROM ai_playerbot_travelnode");
    WorldDatabase.PExecute("DELETE FROM ai_playerbot_travelnode_link");
    WorldDatabase.PExecute("DELETE FROM ai_playerbot_travelnode_path");

    WorldDatabase.CommitTransaction();

    std::unordered_map<TravelNode*, uint32> saveNodes;
    std::vector<TravelNode*> anodes = sTravelNodeMap.getNodes();

    std::sort(anodes.begin(), anodes.end(), [](TravelNode* i, TravelNode* j) {return i->getName() + std::to_string(i->getMapId()) + std::to_string(i->getX()) < j->getName() + std::to_string(j->getMapId()) + std::to_string(j->getX()); });

    WorldDatabase.BeginTransaction();

    BarGoLink bar(anodes.size());
    for (uint32 i = 0; i < anodes.size(); i++)
    {
        TravelNode* node = anodes[i];

        std::string name = node->getName();
        name.erase(remove(name.begin(), name.end(), '\''), name.end());

        WorldDatabase.PExecute("INSERT INTO `ai_playerbot_travelnode` (`id`, `name`, `map_id`, `x`, `y`, `z`, `linked`) VALUES ('%u', '%s', '%d', '%f', '%f', '%f', '%d')"
            , i, name.c_str(), node->getMapId(), node->getX(), node->getY(), node->getZ(), (node->isLinked() ? 1 : 0));

        saveNodes.insert(std::make_pair(node, i));

        bar.step();
    }

    WorldDatabase.CommitTransaction();

    sLog.outString(">> Saved " SIZEFMTD " travelNodes.", anodes.size());

    {
        uint32 paths = 0, points = 0;
        BarGoLink bar(anodes.size());

        WorldDatabase.BeginTransaction();

        for (uint32 i = 0; i < anodes.size(); i++)
        {
            TravelNode* node = anodes[i];

            std::vector<std::pair<TravelNode*, TravelNodePath*>> links;

            for (auto& link : *node->getLinks())
                links.push_back(std::make_pair(link.first, link.second));

            std::sort(links.begin(), links.end(), [](std::pair<TravelNode*, TravelNodePath*> i, std::pair<TravelNode*, TravelNodePath*> j) {return i.first->getName() + std::to_string(i.first->getMapId()) + std::to_string(i.first->getX()) < j.first->getName() + std::to_string(j.first->getMapId()) + std::to_string(j.first->getX()); });

            for (auto& link : links)
            {
                TravelNodePath* path = link.second;

                WorldDatabase.PExecute("INSERT INTO `ai_playerbot_travelnode_link` (`node_id`, `to_node_id`,`type`,`object`,`distance`,`swim_distance`, `extra_cost`,`calculated`, `max_creature_0`,`max_creature_1`,`max_creature_2`) VALUES ('%d','%d', '%d', '%lu', '%f', '%f', '%f', '%d', '%d', '%d', '%d')"
                    , i
                    , saveNodes.find(link.first)->second
                    , uint8(path->getPathType())
                    , path->getPathObject()
                    , path->getDistance()
                    , path->getSwimDistance()
                    , path->getExtraCost()
                    , (path->getCalculated() ? 1 : 0)
                    , path->getMaxLevelCreature()[0]
                    , path->getMaxLevelCreature()[1]
                    , path->getMaxLevelCreature()[2]);

                paths++;

                std::vector<WorldPosition> ppath = path->getPath();

                for (uint32 j = 0; j < ppath.size(); j++)
                {
                    WorldPosition point = ppath[j];
                    WorldDatabase.PExecute("INSERT INTO `ai_playerbot_travelnode_path` (`node_id`, `to_node_id`, `nr`, `map_id`, `x`, `y`, `z`) VALUES ('%d', '%d', '%d','%d', '%f', '%f', '%f')"
                        , i
                        , saveNodes.find(link.first)->second
                        , j
                        , point.getMapId()
                        , point.getX()
                        , point.getY()
                        , point.getZ());

                    points++;
                }
            }

            bar.step();
        }

        WorldDatabase.CommitTransaction();

        sLog.outString(">> Saved %d travelNode Paths, %d points.", paths,points);
    }
}

void TravelNodeMap::loadNodeStore()
{    
    std::string query = "SELECT id, name, map_id, x, y, z, linked FROM ai_playerbot_travelnode";

    std::unordered_map<uint32, TravelNode*> saveNodes;   

    {
        auto result = WorldDatabase.PQuery("%s", query.c_str());

        if (result)
        {
            BarGoLink bar(result->GetRowCount());
            do
            {
                Field* fields = result->Fetch();
                bar.step();

                TravelNode* node = addNode(WorldPosition(fields[2].GetUInt32(), fields[3].GetFloat(), fields[4].GetFloat(), fields[5].GetFloat()), fields[1].GetCppString(), true);

                // TRAVEL_GRAPH_FALLBACK_M1_20261025: walk nodes for organic TESTBOTs only.
                if (node && travel_fallback::IsOrganicOnlyNodeName(node->getName()))
                    m_organicOnlyNodes.insert(node);

                if (fields[6].GetBool())
                    node->setLinked(true);
                else
                    hasToGen = true;

                saveNodes.insert(std::make_pair(fields[0].GetUInt32(), node));

            } while (result->NextRow());

            sLog.outString(">> Loaded " SIZEFMTD " travelNodes.", saveNodes.size());
        }
        else
        {
            hasToFullGen = true;
            sLog.outString();
            sLog.outErrorDb(">> Error loading travelNodes.");
            return;
        }
    }

    {
        //                     0        1          2    3      4         5              6          7          8               9             10 
        std::string query = "SELECT node_id, to_node_id,type,object,distance,swim_distance, extra_cost,calculated, max_creature_0,max_creature_1,max_creature_2 FROM ai_playerbot_travelnode_link";

        auto result = WorldDatabase.PQuery("%s", query.c_str());

        if (result)
        {
            BarGoLink bar(result->GetRowCount());
            do
            {
                Field* fields = result->Fetch();
                bar.step();

                // TRAVEL_GRAPH_FALLBACK_M1_20261025: a link to a missing node id is
                // skipped (find()->second on end() was undefined behaviour).
                auto const startIt = saveNodes.find(fields[0].GetUInt32());
                auto const endIt = saveNodes.find(fields[1].GetUInt32());
                TravelNode* startNode = startIt == saveNodes.end() ? nullptr : startIt->second;
                TravelNode* endNode = endIt == saveNodes.end() ? nullptr : endIt->second;

                if (!startNode || !endNode)
                    continue;

                startNode->setPathTo(endNode, TravelNodePath(fields[4].GetFloat(), fields[6].GetFloat(), fields[2].GetUInt8(), fields[3].GetUInt64(), fields[7].GetBool(), { fields[8].GetUInt8(),fields[9].GetUInt8(),fields[10].GetUInt8() }, fields[5].GetFloat()), true);

                if (!fields[7].GetBool())
                    hasToGen = true;

            } while (result->NextRow());

            sLog.outString(">> Loaded " SIZEFMTD " travelNode paths.", result->GetRowCount());
        }
        else
        {
            sLog.outString();
            sLog.outErrorDb(">> Error loading travelNode links.");
        }
    }

    {
        //                     0        1           2   3      4   5  6
        std::string query = "SELECT node_id, to_node_id, nr, map_id, x, y, z FROM ai_playerbot_travelnode_path order by node_id, to_node_id, nr";

        auto result = WorldDatabase.PQuery("%s", query.c_str());

        if (result)
        {
            BarGoLink bar(result->GetRowCount());
            do
            {
                Field* fields = result->Fetch();
                bar.step();

                // TRAVEL_GRAPH_FALLBACK_M1_20261025: skip rows of a missing node id.
                auto const startIt = saveNodes.find(fields[0].GetUInt32());
                auto const endIt = saveNodes.find(fields[1].GetUInt32());
                TravelNode* startNode = startIt == saveNodes.end() ? nullptr : startIt->second;
                TravelNode* endNode = endIt == saveNodes.end() ? nullptr : endIt->second;

                if (!startNode || !endNode || !startNode->hasPathTo(endNode))
                    continue;

                TravelNodePath* path = startNode->getPathTo(endNode);

                std::vector<WorldPosition> ppath = path->getPath();
                ppath.push_back(WorldPosition(fields[3].GetUInt32(), fields[4].GetFloat(), fields[5].GetFloat(), fields[6].GetFloat()));

                path->setPath(ppath);

                if (path->getCalculated())
                    path->setComplete(true);

            } while (result->NextRow());

            sLog.outString(">> Loaded " SIZEFMTD " travelNode paths points.", result->GetRowCount());
        }
        else
        {
            sLog.outString();
            sLog.outErrorDb(">> Error loading travelNode paths.");
        }

        //Hotfix inverses transport paths. No longer needed if using db data after (todo date when refreshing next nodes)

        for (auto& node : getNodes())
        {
            for (auto& [endNode, path] : *node->getPaths())
            {
                if (path.getPathType() != TravelNodePathType::transport)
                    continue;

                if (path.getPath().empty())
                    continue;

                if (path.getPath().front() == *node->getPosition() || path.getPath().back() == *endNode->getPosition())
                    continue;

                if (path.getPath().front() != *endNode->getPosition() || path.getPath().back() != *node->getPosition())
                    continue;
                
                std::vector<WorldPosition> newPath = path.getPath();
                std::reverse(newPath.begin(), newPath.end());
                path.setPath(newPath);
            }
        }

        //Hotfix taxipaths not starting at nodes. No longer needed if using db data after (todo date when refreshing next nodes)
        for (auto& node : getNodes())
        {
            for (auto& [endNode, path] : *node->getPaths())
            {
                if (path.getPathType() != TravelNodePathType::flightPath)
                    continue;

                if (path.getPath().empty())
                    continue;

                if (path.getPath().front() == *node->getPosition() || path.getPath().back() == *endNode->getPosition())
                    continue;

                std::vector<WorldPosition> oldPath = path.getPath();
                std::vector<WorldPosition> newPath;
                
                newPath.push_back(*node->getPosition());
                    
                newPath.insert(newPath.end(), oldPath.begin(), oldPath.end());

                newPath.push_back(*endNode->getPosition());
                
                path.setPath(newPath);
            }
        }

        // Persisted walk geometry can outlive route/pathfinder corrections.
        // Rebuild distance and water exposure from the actual stored points so
        // A* does not keep selecting stale shortcuts through water.
        uint32 normalizedWalkPaths = 0;
        uint32 walkPathsWithSwimming = 0;
        for (auto& node : getNodes())
        {
            for (auto& [endNode, path] : *node->getPaths())
            {
                if (path.getPathType() != TravelNodePathType::walk || path.getPath().size() < 2)
                    continue;

                if (path.recalculateGeometry())
                    ++normalizedWalkPaths;
                if (path.getSwimDistance() > 0.1f)
                    ++walkPathsWithSwimming;
            }
        }
        sLog.outString(">> Normalized %u playerbot walk-path geometries; %u paths include swimming.",
            normalizedWalkPaths, walkPathsWithSwimming);

        // Restore the native playerbot taxi preference from the loaded spline.
        // This is intentionally much cheaper than physical flight duration so
        // roads and ocean shortcuts do not displace an available taxi route.
        uint32 normalizedFlightPaths = 0;
        for (auto& node : getNodes())
        {
            for (auto& [endNode, path] : *node->getPaths())
            {
                if (path.getPathType() != TravelNodePathType::flightPath || path.getPath().size() < 2)
                    continue;

                path.setPathAndCost(path.getPath(), PLAYERBOT_TAXI_ROUTE_DIVISOR);
                ++normalizedFlightPaths;
            }
        }
        sLog.outString(">> Normalized %u playerbot flight-path costs to native route preference.", normalizedFlightPaths);
    }
}

void TravelNodeMap::calcMapOffset()
{
    mapOffsets.push_back(std::make_pair(0, WorldPosition(0, 0, 0, 0, 0)));
    mapOffsets.push_back(std::make_pair(1, WorldPosition(1, -3680.0, 13670.0, 0, 0)));
    mapOffsets.push_back(std::make_pair(530, WorldPosition(530, 15000.0, -20000.0, 0, 0)));
    mapOffsets.push_back(std::make_pair(571, WorldPosition(571, 10000.0, 5000.0, 0, 0)));

    std::vector<uint32> mapIds;

    for (auto& node : m_nodes)
    {
        if (!node->getPosition()->isOverworld())
            if (std::find(mapIds.begin(), mapIds.end(), node->getMapId()) == mapIds.end())
                mapIds.push_back(node->getMapId());
    }

    std::sort(mapIds.begin(), mapIds.end());

    std::vector<WorldPosition> min, max;

    for (auto& mapId : mapIds)
    {
        bool doPush = true;
        for (auto& node : m_nodes)
        {
            if (node->getMapId() != mapId)
                continue;

            if (doPush)
            {
                min.push_back(*node->getPosition());
                max.push_back(*node->getPosition());
                doPush = false;
            }
            else
            {
                min.back().setX(std::min(min.back().getX(), node->getX()));
                min.back().setY(std::min(min.back().getY(), node->getY()));
                max.back().setX(std::max(max.back().getX(), node->getX()));
                max.back().setY(std::max(max.back().getY(), node->getY()));
            }
        }
    }

    WorldPosition curPos = WorldPosition(0, -13000, -13000, 0, 0);
    WorldPosition endPos = WorldPosition(0, 3000, -13000, 0, 0);

    uint32 i = 0;
    float maxY = 0;
    //+X -> -Y
    for (auto& mapId : mapIds)
    {
        mapOffsets.push_back(std::make_pair(mapId, WorldPosition(mapId, curPos.getX() - min[i].getX(), curPos.getY() - max[i].getY(), 0, 0)));

        maxY = std::max(maxY, (max[i].getY() - min[i].getY() + 500));
        curPos.setX(curPos.getX() + (max[i].getX() - min[i].getX() + 500));

        if (curPos.getX() > endPos.getX())
        {
            curPos.setY(curPos.getY() - maxY);
            curPos.setX(-13000);
        }
    }
}

#define PRINT_PATH(link, path)                                                                                                                                                                                                  \
    if (sPlayerbotAIConfig.hasLog("deadzone.csv"))                                                                                                                                                                              \
    {                                                                                                                                                                                                                           \
        std::ostringstream out;                                                                                                                                                                                                 \
        out << sPlayerbotAIConfig.GetTimestampStr() << "+00," << bot->GetName() << "," << type << "," << uid << "," << reason << "," << prevReason << "," << status << "," << startPos.print() << "," << endPos.print() << ","; \
        WorldPosition().printWKT(link, out, 1);                                                                                                                                                                                 \
        WorldPosition().printWKT(path, out, 1);                                                                                                                                                                                 \
        out << "type=0 points=" << route.size() << " reach=" << std::fixed << std::setprecision(1) << targetDist << " target=" << targetDist << " remain=" << endPos.distance(path.back()) << "," << path.back();               \
        sPlayerbotAIConfig.log("deadzone.csv", out.str().c_str());                                                                                                                                                              \
    }

TravelNodeMap::PathFindResult TravelNodeMap::testPathToLoop(const WorldPosition& startPos, const WorldPosition& endPos, const Unit* bot, uint64 uid, std::vector<WorldPosition> route, std::string type) const
{
    PathFindResult result = {PATHFIND_BLANK, {}};   
    std::vector<WorldPosition> link = {startPos, endPos};

    if (!bot)
        return result;

    std::string reason = "none", prevReason = "none";

    Player* player = (Player*)bot;
    if (GetBotAI(player))
    {
        if (!GetBotAI(player)->GetLastEvent().getSource().empty())
            reason = GetBotAI(player)->GetLastEvent().getSource();

        AiObjectContext* context = GetBotAI(player)->GetAiObjectContext();
        if (context)
        {
            LastMovement& lastMove = context->GetValue<LastMovement&>("last movement")->Get();
            if (!(!lastMove.moveEvent) && !lastMove.moveEvent.getSource().empty())
            {
                prevReason = lastMove.moveEvent.getSource();
            }
        }
    }

    

    if (uid == 0)
        uid = urand(0, UINT32_MAX) * urand(0, UINT32_MAX);

    float targetDist = startPos.distance(endPos);
    std::string status = "ok";

    if (!route.empty())
    {
        if (type == "route")
            status = "route";

        PRINT_PATH(link, route)

        result.type = PATHFIND_NORMAL;
        result.path = route;

        return result;
    }

    std::vector<WorldPosition> fullPath = startPos.getPathTo(endPos, bot);

    if (endPos.isPathTo(fullPath, 1.0f))
    {
        result.type = PATHFIND_NORMAL;
        result.path = fullPath;
        status = "ok";

        PRINT_PATH(link, fullPath)

        return result;
    }

    std::unique_ptr<PathFinder> pathfinder = std::make_unique<PathFinder>(bot);

    pathfinder->setAreaCost(NAV_AREA_WATER, 10.0f);
    pathfinder->setAreaCost(12, 5.0f);
    pathfinder->setAreaCost(13, 20.0f);

    PointsArray points;
    PathType pathType;
    WorldPosition currentPos = startPos;
    fullPath = {currentPos};

    for (uint8 i = 0; i < 40; i++)
    {
        pathfinder->calculate(currentPos.getVector3(), endPos.getVector3(), false);

        pathType = pathfinder->getPathType();
        points = pathfinder->getPath();

        std::vector<WorldPosition> subPath = currentPos.fromPointsArray(points);

        if (!(pathType & PathType::PATHFIND_INCOMPLETE) && !(pathType & PathType::PATHFIND_NORMAL))
            break;

        if (subPath.empty() || currentPos.distance(subPath.back()) < sPlayerbotAIConfig.targetPosRecalcDistance)
            break;

        fullPath.insert(fullPath.end(), std::next(subPath.begin(), 1), subPath.end());

        currentPos = subPath.back();

        if (endPos.isPathTo(subPath))
            break;
    }

    result.type = pathType;
    result.path = fullPath;

    if (fullPath.size() < 2) //No path at all. 
    {
        status = "no path";
        PRINT_PATH(link, fullPath)
        return result;
    }

    if (fullPath.size() == 2 && fullPath.front().distance(fullPath.back()) > 5.0f)
    {
        status = "no path jump";
        PRINT_PATH(link, fullPath)
        return result;
    }

    if (endPos.isPathTo(fullPath)) //We reached the end correctly but only after it failed before?
    {
        status = "ok on debug";
        PRINT_PATH(link, fullPath)
        return result;
    }

    float distRemaining = fullPath.back().distance(endPos);
    float distRatio = distRemaining / targetDist;

    if (distRatio > 0.9f)
        status = "stuck at start";
    else if (distRemaining < 5.0f)     // tune this — close in absolute terms
        status = "near miss 5y";
    else if (distRemaining < 10.0f) // tune this — close in absolute terms
        status = "near miss 10y";
    if (distRatio <= 0.1f)
        status = "near miss 10%";
    if (distRatio <= 0.2f)
        status = "near miss 20%";
    else
        status = "partial";
        
    PRINT_PATH(link, fullPath)

    return result;
}

WorldPosition TravelNodeMap::getMapOffset(uint32 mapId)
{
    for (auto& offset : mapOffsets)
    {
        if (offset.first == mapId)
            return offset.second;
    }

    return WorldPosition(mapId, 0, 0, 0, 0);
}

// =============================================================================
// TRAVEL_GRAPH_REPAIR_20261031
// G2 repair pass, R1 link danger, R2/R3 safe routing helpers, R5 log.
// See RouteSafety.h for the rule and tests/ for the offline proof.
// =============================================================================

namespace
{
    bool EndsWith(std::string const& s, char const* tail)
    {
        size_t const n = strlen(tail);
        return s.size() >= n && s.compare(s.size() - n, n, tail) == 0;
    }

    uint32 WalkLinksOut(TravelNode* node)
    {
        uint32 n = 0;
        for (auto& [to, path] : *node->getLinks())
            if (path->getPathType() == TravelNodePathType::walk)
                ++n;
        return n;
    }

    // TRAVEL_GRAPH_CONNECT_20261101 (G2d): build the walk path a <-> b and keep a link only in the
    // directions the navmesh supports on its own (buildPath would otherwise add the reversed drop).
    std::pair<bool, bool> LinkHonest(TravelNode* a, TravelNode* b)
    {
        bool const out = a->canWalkDirect(b);
        bool const in = b->canWalkDirect(a);
        if (!out && !in)
            return { false, false };
        a->buildPath(b, nullptr, false);   // builds the reverse path too
        if (!out && a->hasLinkTo(b))
            a->removeLinkTo(b, true);
        if (!in && b->hasLinkTo(a))
            b->removeLinkTo(a, true);
        return { a->hasLinkTo(b), b->hasLinkTo(a) };
    }

    std::vector<std::pair<float, float>> PathPoints2d(TravelNode* from, TravelNode* to, TravelNodePath* path)
    {
        std::vector<std::pair<float, float>> pts;
        for (WorldPosition const& p : path->getPath())
            if (p.getMapId() == from->getMapId())
                pts.emplace_back(p.getX(), p.getY());
        if (pts.size() < 2)
            pts = { { from->getX(), from->getY() }, { to->getX(), to->getY() } };
        return pts;
    }

    // Ships and zeppelins (MO_TRANSPORT). Elevators and trams have their own
    // multi-stop handling (elevator transport work of 2026-10-04) and are not
    // touched by the repair pass.
    bool IsMoTransportNode(TravelNode* node)
    {
        uint32 const entry = node->getTransportId();
        GameObjectInfo const* info = entry ? sGOStorage.LookupEntry<GameObjectInfo>(entry) : nullptr;
        return info && info->type == GAMEOBJECT_TYPE_MO_TRANSPORT;
    }

    // R5 counters, summarised in the server log at most every LogIntervalSeconds.
    std::atomic<uint32> g_rsRouteBlocked{ 0 }, g_rsFallbackRefused{ 0 }, g_rsDestFiltered{ 0 }, g_rsGraveyardAvoided{ 0 }, g_rsHealerSkipped{ 0 };
    std::atomic<int64> g_rsLastLog{ 0 };
}

bool TravelNodeMap::isVesselNode(TravelNode* node)
{
    if (!node || !node->isTransport())
        return false;
    std::string const name = node->getName();
    return !EndsWith(name, "dock") && !EndsWith(name, "entry");
}

uint32 TravelNodeMap::repairTravelGraph()
{
    auto const& cfg = sPlayerbotAIConfig.graphRepair;
    if (!cfg.enabled)
    {
        sLog.outString("TravelGraphRepair: disabled.");
        return 0;
    }

    auto const started = std::chrono::steady_clock::now();
    std::vector<TravelNode*> repair;      // nodes that get walk links below
    std::set<uint32> touchedMaps;
    uint32 docksAdded = 0, coverageAdded = 0;

    // Incoming walk links (the node store keeps only outgoing ones).
    std::unordered_set<TravelNode*> walkTargets;
    for (TravelNode* node : m_nodes)
        for (auto& [to, path] : *node->getLinks())
            if (path->getPathType() == TravelNodePathType::walk)
                walkTargets.insert(to);

    // ---- G2a: vessel stops without a dock ---------------------------------
    std::vector<TravelNode*> const snapshot = m_nodes;
    for (TravelNode* vessel : snapshot)
    {
        if (!isVesselNode(vessel) || !IsMoTransportNode(vessel))
            continue;

        bool hasDock = false;
        for (auto& [to, path] : *vessel->getLinks())
            if (path->getPathType() == TravelNodePathType::transport && to->getMapId() == vessel->getMapId() && !isVesselNode(to))
                hasDock = true;
        if (hasDock)
            continue;

        uint32 const transportEntry = vessel->getTransportId();
        WorldPosition dockPos;
        if (!snapDockPoint(*vessel->getPosition(), dockPos))
        {
            sLog.outString("TravelGraphRepair: vessel stop '%s' map %u (%.1f, %.1f, %.1f) transport %u: no walkable ground within %.0f yd, no dock (stop stays a last-resort start node).",
                vessel->getName().c_str(), vessel->getMapId(), vessel->getX(), vessel->getY(), vessel->getZ(), transportEntry, cfg.dockRadius);
            continue;
        }

        TravelNode* dock = addNode(dockPos, vessel->getName() + "dock", true, false);
        TravelNodePath hop(dockPos.distance(*vessel->getPosition()), 0.1f, (uint8)TravelNodePathType::transport, transportEntry, true);
        hop.setComplete(true);
        hop.setPath({ dockPos, *vessel->getPosition() });
        dock->setPathTo(vessel, hop, true);
        hop.setPath({ *vessel->getPosition(), dockPos });
        vessel->setPathTo(dock, hop, true);
        repair.push_back(dock);
        touchedMaps.insert(dock->getMapId());
        ++docksAdded;
        sLog.outString("TravelGraphRepair: added dock for '%s' map %u at (%.1f, %.1f, %.1f), %.1f yd from the stop.",
            vessel->getName().c_str(), dock->getMapId(), dockPos.getX(), dockPos.getY(), dockPos.getZ(), dockPos.distance(*vessel->getPosition()));
    }

    // ---- G2b: ship / zeppelin docks without any walk link ----------------------
    for (TravelNode* node : snapshot)
    {
        if (!node->isTransport() || isVesselNode(node) || isGossipTaxiNode(node) || !IsMoTransportNode(node))
            continue;
        if (WalkLinksOut(node) || walkTargets.count(node))
            continue;
        repair.push_back(node);
        touchedMaps.insert(node->getMapId());
        sLog.outString("TravelGraphRepair: dock '%s' map %u (%.1f, %.1f, %.1f) has no walk link, linking.",
            node->getName().c_str(), node->getMapId(), node->getX(), node->getY(), node->getZ());
    }

    // ---- G2c: coverage nodes on the continents ------------------------------
    if (cfg.coverage)
    {
        route_safety::NodeIndex<TravelNode*> all;
        for (TravelNode* node : m_nodes)
            all.Add(node->getMapId(), node->getX(), node->getY(), node);

        std::vector<route_safety::Anchor> npcs;
        for (uint32 mapId : { 0u, 1u })
        {
            for (auto& creaturePair : WorldPosition(mapId, 1, 1).getCreaturesNear())
            {
                CreatureData const& data = creaturePair->second;
                CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(data.creature_id[0]);
                if (!info || !(info->NpcFlags & (route_safety::kNpcService | route_safety::kNpcQuestGiver)))
                    continue;
                if (sTravelMgr.IsEventOnlySpawn(creaturePair->first))
                    continue;
                if (route_safety::IsTriggerSpawn(info->unit_flags, info->ExtraFlags, info->name.c_str()))
                    continue;
                npcs.push_back(route_safety::Anchor{ data.position.mapid, data.position.coord_x, data.position.coord_y, data.position.coord_z, info->NpcFlags, info->entry });
            }
        }

        auto covered = [&all](uint32 map, float x, float y, float z, float radius)
        {
            bool found = false;
            all.ForEachWithin(map, x, y, radius, [&](TravelNode* node, float)
            {
                if (node->getPosition()->distance(WorldPosition(map, x, y, z)) < radius)
                    found = true;
            });
            return found;
        };

        for (route_safety::Anchor const& anchor : route_safety::SelectCoverageAnchors(npcs, covered, cfg.coverRadius, cfg.mergeRadius))
        {
            loadNavTilesFor(anchor.map, anchor.x, anchor.y, anchor.x, anchor.y);
            dtNavMeshQuery const* query = MMAP::MMapFactory::createOrGetMMapManager()->GetNavMeshQuery(anchor.map);
            if (!query)
                continue;
            dtQueryFilter filter;
            TravelNav::MakeFilter(filter);
            float snapped[3];
            if (!TravelNav::Snap(query, filter, TravelNav::Pt{ anchor.x, anchor.y, anchor.z }, 5.0f, 10.0f, snapped))
                continue;

            CreatureInfo const* info = sObjectMgr.GetCreatureTemplate(anchor.entry);
            std::string const name = (info ? info->name : std::string("NPC")) + " (coverage)";
            TravelNode* node = addNode(WorldPosition(anchor.map, snapped[2], snapped[0], snapped[1], 0.0f), name, true, true);
            if (WalkLinksOut(node))
                continue; // an existing node within 5 yd
            all.Add(node->getMapId(), node->getX(), node->getY(), node);
            repair.push_back(node);
            m_coverageRepair.push_back(node);   // G2d checks it after the gossip taxi nodes
            touchedMaps.insert(node->getMapId());
            ++coverageAdded;
        }
    }

    if (repair.empty())
    {
        sLog.outString("TravelGraphRepair: graph complete, nothing to repair.");
        return 0;
    }

    // ---- link every repair node to its nearest nodes (both directions) ------
    std::unordered_set<TravelNode*> const repairSet(repair.begin(), repair.end());
    sTravelMgr.SetMobAvoidArea();
    uint32 linksBefore = 0, linksAfter = 0;
    for (TravelNode* node : m_nodes)
        linksBefore += WalkLinksOut(node);

    for (TravelNode* node : repair)
    {
        std::vector<std::pair<float, TravelNode*>> candidates;
        for (TravelNode* other : m_map_nodes[node->getMapId()])
        {
            if (other == node || isVesselNode(other) || isGossipTaxiNode(other))
                continue;
            // Only nodes that are part of the walk network, or other repair nodes.
            if (!WalkLinksOut(other) && !walkTargets.count(other) && !repairSet.count(other))
                continue;
            float const d = node->getDistance(other);
            if (d <= cfg.linkRadius)
                candidates.emplace_back(d, other);
        }
        std::sort(candidates.begin(), candidates.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
        if (candidates.size() > cfg.linkCount)
            candidates.resize(cfg.linkCount);

        for (auto& [d, other] : candidates)
        {
            m_repairTried.insert({ node, other });
            if (node->hasCompletePathTo(other) && other->hasCompletePathTo(node))
                continue;
            LinkHonest(node, other);   // G2d: no reversed drop/cliff links
        }
        node->setLinked(true);
    }

    for (uint32 mapId : touchedMaps)
        for (TravelNode* node : getNodes(WorldPosition(mapId, 1, 1)))
            node->clearRoutes();

    calculatePathCosts();

    for (TravelNode* node : m_nodes)
        linksAfter += WalkLinksOut(node);

    uint32 unlinked = 0;
    for (TravelNode* node : repair)
    {
        uint32 const walk = WalkLinksOut(node);
        if (!walk)
            ++unlinked;
        sLog.outString("TravelGraphRepair: '%s' map %u (%.1f, %.1f, %.1f): %u walk link(s).",
            node->getName().c_str(), node->getMapId(), node->getX(), node->getY(), node->getZ(), walk);
    }

    if (cfg.persist)
        hasToSave = true;

    float const seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();
    sLog.outString(">> TravelGraphRepair (%s): %u dock(s) added, %u coverage node(s) added, %u node(s) linked (%u still without walk link), walk links %u -> %u, %.1f s, %s.",
        route_safety::Marker(), docksAdded, coverageAdded, uint32(repair.size()) - unlinked, unlinked, linksBefore, linksAfter, seconds,
        cfg.persist ? "saved with the node store" : "runtime only (not saved)");
    return uint32(repair.size());
}

uint32 TravelNodeMap::connectCoverageNodes()
{
    std::vector<TravelNode*> pending;
    pending.swap(m_coverageRepair);
    std::set<std::pair<TravelNode*, TravelNode*>> tried;
    tried.swap(m_repairTried);

    auto const& cfg = sPlayerbotAIConfig.graphRepair;
    if (!cfg.enabled || pending.empty())
        return 0;

    auto const started = std::chrono::steady_clock::now();

    // The network every bot uses: largest strongly connected component of the continents
    // (walk, transport, area trigger, portal; flights only for the gossip taxi nodes).
    std::vector<TravelNode*> continent;
    for (TravelNode* node : m_nodes)
        if (node->getMapId() == 0 || node->getMapId() == 1)
            continent.push_back(node);

    std::function<std::unordered_set<TravelNode*>()> const mainScc = [&]()
    {
        return travel_connect::LargestScc<TravelNode*>(continent, [this](TravelNode* v, std::vector<TravelNode*>& out)
        {
            for (auto& [to, path] : *v->getLinks())
                if (path->getPathType() != TravelNodePathType::flightPath || isGossipTaxiNode(v) || isGossipTaxiNode(to))
                    out.push_back(to);
        });
    };

    std::function<std::vector<TravelNode*>(TravelNode*, std::unordered_set<TravelNode*> const&)> const candidates =
        [&](TravelNode* node, std::unordered_set<TravelNode*> const& main)
    {
        std::vector<std::pair<float, TravelNode*>> near;
        for (TravelNode* other : m_map_nodes[node->getMapId()])
        {
            if (other == node || !main.count(other) || isVesselNode(other) || isGossipTaxiNode(other))
                continue;
            if (tried.count({ node, other }) || tried.count({ other, node }))
                continue;
            float const d = node->getDistance(other);
            if (d <= cfg.connectRadius)
                near.emplace_back(d, other);
        }
        std::sort(near.begin(), near.end(), [](auto const& a, auto const& b) { return a.first < b.first; });
        std::vector<TravelNode*> result;
        result.reserve(near.size());
        for (auto& [d, other] : near)
            result.push_back(other);
        return result;
    };

    std::function<std::pair<bool, bool>(TravelNode*, TravelNode*)> const link = [&](TravelNode* a, TravelNode* b)
    {
        tried.insert({ a, b });
        return LinkHonest(a, b);
    };

    travel_connect::ConnectStats stats;
    std::vector<TravelNode*> const still = travel_connect::ConnectToMain<TravelNode*>(pending, mainScc, candidates, link, cfg.connectAttempts, stats);

    uint32 dropped = 0;
    for (TravelNode* node : still)
    {
        sLog.outString("TravelGraphConnect: '%s' map %u (%.1f, %.1f, %.1f) is not in the main network both ways (walk links out %u)%s.",
            node->getName().c_str(), node->getMapId(), node->getX(), node->getY(), node->getZ(), WalkLinksOut(node),
            cfg.dropUnconnected ? ", removed" : ", kept (DropUnconnected = 0)");
        if (cfg.dropUnconnected)
        {
            removeNode(node);
            ++dropped;
        }
    }

    if (stats.linksOut || stats.linksIn || dropped)
    {
        for (uint32 mapId : { 0u, 1u })
            for (TravelNode* node : getNodes(WorldPosition(mapId, 1, 1)))
                node->clearRoutes();
        calculatePathCosts();
        if (cfg.persist)
            hasToSave = true;
    }

    float const seconds = std::chrono::duration<float>(std::chrono::steady_clock::now() - started).count();
    sLog.outString(">> TravelGraphConnect (TRAVEL_GRAPH_CONNECT_20261101): %u coverage node(s), %u outside the main network, %u connected "
        "(%u pair(s) tried, walk links +%u out / +%u in), %u %s, %.1f s.",
        uint32(pending.size()), stats.outside, stats.connected, stats.attempts, stats.linksOut, stats.linksIn, uint32(still.size()),
        cfg.dropUnconnected ? "removed" : "kept unconnected", seconds);
    return stats.connected;
}

route_safety::LinkDanger TravelNodeMap::linkDanger(TravelNode* from, TravelNode* to, TravelNodePath* path) const
{
    if (path->getDanger().known)
        return path->getDanger();

    route_safety::DangerGrid const& grid = sTravelMgr.GetRouteDangerGrid();
    auto const& cfg = sPlayerbotAIConfig.routeSafety;
    if (!grid.IsFinished())
        return route_safety::LinkDanger();

    if (path->getPathType() == TravelNodePathType::walk)
        return grid.WalkDanger(from->getMapId(), PathPoints2d(from, to, path), cfg.densify);

    if (path->getPathType() == TravelNodePathType::transport && isVesselNode(from) && !isVesselNode(to))
        return grid.ArrivalDanger(to->getMapId(), to->getX(), to->getY(), cfg.arrivalRadius);

    route_safety::LinkDanger none;
    none.known = true;
    return none;
}

void TravelNodeMap::computeRouteSafety()
{
    m_nodeIndex.Clear();
    for (TravelNode* node : m_nodes)
        if (!isVesselNode(node))
            m_nodeIndex.Add(node->getMapId(), node->getX(), node->getY(), node);

    if (!sPlayerbotAIConfig.routeSafety.enabled)
    {
        sLog.outString("RouteSafety: disabled.");
        return;
    }

    if (!sTravelMgr.GetRouteDangerGrid().IsFinished())
        sTravelMgr.LoadMobLevelGrid();

    uint32 judged = 0, unsafeAt5[2] = { 0, 0 }, unsafeAt10[2] = { 0, 0 };
    route_safety::Config const& cfg = sPlayerbotAIConfig.routeSafety;
    for (TravelNode* node : m_nodes)
    {
        for (auto& [to, path] : *node->getLinks())
        {
            route_safety::LinkDanger danger = linkDanger(node, to, path);
            danger.known = true;
            path->setDanger(danger);
            ++judged;
            for (uint8 t = 0; t < 2; ++t)
            {
                route_safety::Context ctx;
                ctx.active = true;
                ctx.team = t;
                ctx.level = 5;
                if (route_safety::Judge(danger, ctx, cfg) != route_safety::Verdict::Safe)
                    ++unsafeAt5[t];
                ctx.level = 10;
                if (route_safety::Judge(danger, ctx, cfg) != route_safety::Verdict::Safe)
                    ++unsafeAt10[t];
            }
        }
    }
    // A walk link and its reverse share one danger (the higher of both): the
    // two directions are often sampled along different points, and a lower
    // value one way would let a bot walk in where it cannot walk out.
    for (TravelNode* node : m_nodes)
        for (auto& [to, path] : *node->getLinks())
        {
            if (path->getPathType() != TravelNodePathType::walk || node > to)
                continue;
            auto back = to->getLinks()->find(node);
            if (back == to->getLinks()->end() || back->second->getPathType() != TravelNodePathType::walk)
                continue;
            route_safety::LinkDanger merged = route_safety::Merge(path->getDanger(), back->second->getDanger());
            path->setDanger(merged);
            back->second->setDanger(merged);
        }
    // Unsafe counts after the merge.
    for (uint8 t = 0; t < 2; ++t)
        unsafeAt5[t] = unsafeAt10[t] = 0;
    for (TravelNode* node : m_nodes)
        for (auto& [to, path] : *node->getLinks())
            for (uint8 t = 0; t < 2; ++t)
            {
                route_safety::Context ctx;
                ctx.active = true;
                ctx.team = t;
                ctx.level = 5;
                if (route_safety::Judge(path->getDanger(), ctx, cfg) != route_safety::Verdict::Safe)
                    ++unsafeAt5[t];
                ctx.level = 10;
                if (route_safety::Judge(path->getDanger(), ctx, cfg) != route_safety::Verdict::Safe)
                    ++unsafeAt10[t];
            }

    // Reverse adjacency for safeReachable (read-only after startup).
    m_reverseLinks.clear();
    for (TravelNode* node : m_nodes)
        for (auto& [to, path] : *node->getLinks())
            m_reverseLinks[to].emplace_back(node, path);

    m_routeSafetyReady = true;
    sLog.outString(">> RouteSafety (%s): %u links judged; unsafe for level 5 A/H %u/%u, level 10 A/H %u/%u (mob > L+%u, hostile guard >= L+%u, vessel hops by arrival).",
        route_safety::Marker(), judged, unsafeAt5[0], unsafeAt5[1], unsafeAt10[0], unsafeAt10[1], cfg.mobMargin, cfg.guardMargin);
}

// ALL_BOTS_GENERIC_FIX_SCOPE_20261115_A4: live travel uses the roster snapshot
// for R2 and R3. Recovery has its own landing context.
route_safety::Context TravelNodeMap::travelRouteSafetyContext(Unit* unit)
{
    route_safety::Context ctx;
    if (!sPlayerbotAIConfig.routeSafety.enabled)
        return ctx;

    Player* bot = dynamic_cast<Player*>(unit);
    PlayerbotAI* ai = bot ? GetBotAI(bot) : nullptr;
    if (!ai || !bot->GetSession() || ai->IsRealPlayer() || !bot->IsAlive() ||
        !bot->IsInWorld() || !bot->GetMap() || bot->GetMap()->Instanceable() || bot->InBattleGround() ||
        ai->HasRealPlayerMaster())
        return ctx;

    ctx.level = bot->GetLevel();
    if (auto roster = bot->GetRouteRoster())
    {
        // Roster publication is independent of Group lifetime; the holder
        // lock protects the online Player objects resolved from it.
        HashMapHolder<Player>::ReadGuard guard(HashMapHolder<Player>::GetLock());
        auto const& players = HashMapHolder<Player>::GetContainer();
        ObjectGuid const leaderGuid = roster->leader;
        if (leaderGuid != bot->GetObjectGuid())
        {
            auto const leader = players.find(leaderGuid);
            if (leader != players.end() && leader->second && leader->second->GetSession())
            {
                PlayerbotAI* leaderAi = GetBotAI(leader->second);
                if (!leaderAi || leaderAi->IsRealPlayer())
                    return ctx;
            }
        }
        for (ObjectGuid const& memberGuid : roster->members)
        {
            if (memberGuid == bot->GetObjectGuid())
                continue;
            auto const entry = players.find(memberGuid);
            if (entry == players.end())
                continue;
            Player const* member = entry->second;
            if (member && member->IsInWorld() && member->GetMap() == bot->GetMap())
                ctx.level = std::min(ctx.level, uint32(member->GetLevel()));
        }
    }

    ctx.active = true;
    ctx.team = bot->GetTeam() == ALLIANCE ? route_safety::TEAM_ALLIANCE_VIEW : route_safety::TEAM_HORDE_VIEW;
    ctx.escapeOnly = !bot->GetTransport() && !bot->IsTaxiFlying() && !bot->IsFlying() &&
        sTravelMgr.GetRouteDangerGrid().StartsInDanger(bot->GetMapId(), bot->GetPositionX(),
            bot->GetPositionY(), ctx, sPlayerbotAIConfig.routeSafety);
    return ctx;
}

bool TravelNodeMap::walkAllowed(std::vector<WorldPosition> const& points, route_safety::Context const& safety)
{
    if (!safety.active || points.empty())
        return true;

    uint32 const mapId = points.front().getMapId();
    if (std::any_of(points.begin(), points.end(), [=](WorldPosition const& point) { return point.getMapId() != mapId; }))
        return false;

    return sTravelMgr.GetRouteDangerGrid().AllowsWalk(mapId, points.size(), [&](size_t i)
    {
        return std::make_pair(points[i].getX(), points[i].getY());
    }, safety, sPlayerbotAIConfig.routeSafety);
}

route_safety::Context TravelNodeMap::recoveryRouteSafetyContext(Unit* unit)
{
    Player* bot = dynamic_cast<Player*>(unit);
    PlayerbotAI* ai = bot ? GetBotAI(bot) : nullptr;
    if (!sPlayerbotAIConfig.routeSafety.enabled || !ai || !UsesConsistentDeathRecovery(ai))
        return {};

    // The corpse/ghost will revive at this character's level. Flight and
    // live walk safety remain separate from the danger of a landing.
    return {true, bot->GetTeam() == ALLIANCE ? route_safety::TEAM_ALLIANCE_VIEW : route_safety::TEAM_HORDE_VIEW, bot->GetLevel()};
}

bool TravelNodeMap::linkAllowed(TravelNode* from, TravelNode* to, TravelNodePath* path, route_safety::Context const& ctx) const
{
    if (!ctx.active)
        return true;
    auto const& cfg = sPlayerbotAIConfig.routeSafety;
    auto const& grid = sTravelMgr.GetRouteDangerGrid();
    // GENERIC_DANGER_ESCAPE_FIX_20261115: cached aggregate danger is
    // symmetric. Egress is directional and uses the dispatched walk rule.
    bool const dangerousStart = ctx.escapeOnly &&
        grid.StartsInDanger(from->getMapId(), from->getX(), from->getY(), ctx, cfg);
    if (dangerousStart || (ctx.escapeOnly && path->getPathType() == TravelNodePathType::walk &&
        (cfg.densify <= 0.f || cfg.densify > route_safety::DangerGrid::kCell * 0.5f)))
    {
        if (path->getPathType() != TravelNodePathType::walk || from->getMapId() != to->getMapId())
            return false;
        auto const points = PathPoints2d(from, to, path);
        return grid.AllowsWalk(from->getMapId(), points.size() + 2, [&](size_t i)
        {
            if (!i)
                return std::make_pair(from->getX(), from->getY());
            if (i > points.size())
                return std::make_pair(to->getX(), to->getY());
            return points[i - 1];
        }, ctx, cfg);
    }
    auto const danger = linkDanger(from, to, path);
    return route_safety::Judge(danger, ctx, cfg) == route_safety::Verdict::Safe &&
        (!ctx.escapeOnly || danger.peakMob[ctx.team] <= ctx.level + cfg.mobMargin);
}

TravelNode* TravelNodeMap::nearestIndexedNode(WorldPosition const& pos, float range, float* dist) const
{
    return m_nodeIndex.Nearest(pos.getMapId(), pos.getX(), pos.getY(), range, dist);
}

bool TravelNodeMap::hasReachableNodeNear(WorldPosition const& pos, float range, std::unordered_set<TravelNode*> const& reachable,
    route_safety::Context const* connectorSafety) const
{
    bool found = false;
    m_nodeIndex.ForEachWithin(pos.getMapId(), pos.getX(), pos.getY(), range, [&](TravelNode* node, float distance)
    {
        if (found || distance > range || !reachable.count(node))
            return;
        found = !connectorSafety || sTravelMgr.GetRouteDangerGrid().AllowsWalk(pos.getMapId(), 2, [&](size_t i)
        {
            return i ? std::make_pair(pos.getX(), pos.getY()) : std::make_pair(node->getX(), node->getY());
        }, *connectorSafety, sPlayerbotAIConfig.routeSafety);
    });
    return found;
}

std::unordered_set<TravelNode*> TravelNodeMap::safeReachable(WorldPosition const& pos, route_safety::Context const& ctx,
    TaxiMask const& knownTaxi, uint32 money) const
{
    std::unordered_set<TravelNode*> result;
    if (!ctx.active || !m_routeSafetyReady)
        return result;

    auto const& cfg = sPlayerbotAIConfig.routeSafety;
    auto const& grid = sTravelMgr.GetRouteDangerGrid();
    bool const escaping = ctx.escapeOnly && grid.StartsInDanger(pos.getMapId(), pos.getX(), pos.getY(), ctx, cfg);
    route_safety::Context policy = ctx;
    policy.escapeOnly = escaping;
    // Start: the nearest travel nodes around the bot (never a vessel stop).
    std::vector<std::pair<float, TravelNode*>> starts;
    m_nodeIndex.ForEachWithin(pos.getMapId(), pos.getX(), pos.getY(), 600.0f, [&](TravelNode* node, float d) { starts.emplace_back(d, node); });
    size_t const count = std::min<size_t>(5, starts.size());
    std::partial_sort(starts.begin(), starts.begin() + count, starts.end(),
        [](auto const& a, auto const& b) { return a.first < b.first; });
    starts.resize(count);
    starts.erase(std::remove_if(starts.begin(), starts.end(), [&](auto const& entry)
    {
        TravelNode* node = entry.second;
        return !grid.AllowsWalk(pos.getMapId(), 2, [&](size_t i)
        {
            return i ? std::make_pair(node->getX(), node->getY()) : std::make_pair(pos.getX(), pos.getY());
        }, policy, cfg);
    }), starts.end());
    if (starts.empty())
        return result;

    // Two least-fare traversals. Walk and vessel edges have zero fare;
    // a known flight counts only when departure and return are affordable.
    // SAFE_POCKET_EGRESS_FIX_20261118_P1: dangerReturn = a hop into the
    // backward set was refused for danger only; relaxInto = the round-trip
    // area whose danger-refused entering hops a third pass may use.
    bool dangerReturn = false;
    std::unordered_set<TravelNode*> const* relaxInto = nullptr;
    auto traverse = [&](bool reverse)
    {
        using Fare = std::pair<uint32, TravelNode*>;
        auto moreExpensive = [](Fare const& a, Fare const& b) { return a.first > b.first; };
        std::priority_queue<Fare, std::vector<Fare>, decltype(moreExpensive)> pending(moreExpensive);
        std::unordered_map<TravelNode*, uint32> best;
        std::vector<Fare> sameFare;
        for (auto const& start : starts)
            if (best.emplace(start.second, 0).second)
                sameFare.emplace_back(0, start.second);

        while (!pending.empty() || !sameFare.empty())
        {
            if (sameFare.empty())
            {
                sameFare.push_back(pending.top());
                pending.pop();
            }
            auto const [spent, node] = sameFare.back();
            sameFare.pop_back();
            if (best.find(node)->second != spent)
                continue;

            auto visit = [&](TravelNode* next, TravelNodePath* path)
            {
                if (path->getPathType() == TravelNodePathType::teleportSpell)
                    return;
                uint32 fare = 0;
                if (path->getPathType() == TravelNodePathType::flightPath &&
                    !RouteTaxiFare(uint32(path->getPathObject()), ctx.team, knownTaxi, fare))
                    return;
                if (fare > money - spent)
                    return;
                if (!linkAllowed(reverse ? next : node, reverse ? node : next, path, policy))
                {
                    // SAFE_POCKET_EGRESS_FIX_20261118_P1: same refusal as before;
                    // only the third pass accepts a danger-refused hop into the
                    // round-trip area. Fare and unknown taxi returned above.
                    bool const hop = path->getPathType() != TravelNodePathType::walk;
                    if (reverse && hop && !relaxInto)
                        dangerReturn = true;
                    if (!reverse || !relaxInto || !route_safety::LiftsReturnObligation(
                        route_safety::LinkRefusal::Danger, hop, relaxInto->count(node) != 0))
                        return;
                }
                uint32 const total = spent + fare;
                auto [it, inserted] = best.emplace(next, total);
                if (!inserted && it->second <= total)
                    return;
                it->second = total;
                if (fare)
                    pending.emplace(total, next);
                else
                    sameFare.emplace_back(total, next);
            };
            if (reverse)
            {
                auto const it = m_reverseLinks.find(node);
                if (it != m_reverseLinks.end())
                    for (auto const& [next, path] : it->second)
                        visit(next, path);
            }
            else
                for (auto const& [next, path] : *node->getLinks())
                    visit(next, path);
        }
        return best;
    };

    auto const forward = traverse(false);
    if (escaping)
    {
        // Requiring a return to the trapped origin would forbid the egress.
        for (auto const& entry : forward)
            if (entry.first->getMapId() == pos.getMapId() &&
                !grid.StartsInDanger(entry.first->getMapId(), entry.first->getX(), entry.first->getY(), ctx, cfg))
                result.insert(entry.first);
        return result;
    }

    auto const backward = traverse(true);
    for (auto const& [node, fare] : forward)
    {
        auto const back = backward.find(node);
        if (back != backward.end() && route_safety::CanAffordRoundTrip(money, fare, back->second))
            result.insert(node);
    }

    // SAFE_POCKET_EGRESS_FIX_20261118_P1 (RouteSafety.h LiftsReturnObligation):
    // a forward-safe node whose way back is refused only by danger on a hop
    // entering the round-trip area. Taxi knowledge, fares and the round-trip
    // budget still apply; destinations in danger stay excluded.
    if (dangerReturn && result.size() < forward.size())
    {
        std::unordered_set<TravelNode*> const roundTrip = result;
        relaxInto = &roundTrip;
        auto const relaxed = traverse(true);
        relaxInto = nullptr;
        for (auto const& [node, fare] : forward)
        {
            auto const back = relaxed.find(node);
            if (!roundTrip.count(node) && back != relaxed.end() &&
                route_safety::CanAffordRoundTrip(money, fare, back->second) &&
                !grid.StartsInDanger(node->getMapId(), node->getX(), node->getY(), ctx, cfg))
                result.insert(node);
        }
    }
    return result;
}

void TravelNodeMap::noteRouteSafety(char const* what)
{
    if (!strcmp(what, "route_blocked")) ++g_rsRouteBlocked;
    else if (!strcmp(what, "fallback_refused")) ++g_rsFallbackRefused;
    else if (!strcmp(what, "destination_filtered")) ++g_rsDestFiltered;
    else if (!strcmp(what, "graveyard_avoided")) ++g_rsGraveyardAvoided;
    else if (!strcmp(what, "healer_skipped")) ++g_rsHealerSkipped;

    int64 const now = int64(time(nullptr));
    int64 last = g_rsLastLog.load();
    if (now - last < int64(sPlayerbotAIConfig.routeSafety.logIntervalSeconds) || !g_rsLastLog.compare_exchange_strong(last, now))
        return;

    sLog.outString("RouteSafety (%s): since last report: %u routes without a safe path, %u unsafe walk fallbacks refused, %u destination searches narrowed to the safe graph, %u trap graveyards avoided, %u trap spirit healers skipped.",
        route_safety::Marker(), g_rsRouteBlocked.exchange(0), g_rsFallbackRefused.exchange(0), g_rsDestFiltered.exchange(0), g_rsGraveyardAvoided.exchange(0), g_rsHealerSkipped.exchange(0));
}
