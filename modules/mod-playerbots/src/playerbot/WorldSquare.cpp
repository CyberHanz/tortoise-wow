#include "WorldSquare.h"
#include "TravelMgr.h"


using namespace ai;
void WorldPointContainer::printWKT(std::ostringstream& out, bool squares) const
{
    if (!squares)
    {
        for (auto& p : points)
            out << p->getDisplayX() << " " << p->getDisplayY() << ",";
    }
    {
        for (auto& p : GetSquare())
            out << p.getDisplayX() << " " << p.getDisplayY() << ",";
    }
}

float MapWpSquare::sqOutDistance(const WorldPosition& point) const
{
    if (point.mapid != mapId)
    {
        float minSqDist = FLT_MAX;
        //distance = point -> portal (on map of square)
        for (auto& [portal, distance] : sTravelMgr.sqMapTransDistances(point, mapId))
        {
            // QUEST_SELECTION_FIX_20261018: route length (a + b)^2 for
            // point -> portal -> square, not a^2 + b^2.
            float sqDist = quest_travel_selection::RouteSqDistance(distance, 0.0f, sqDistance(portal));
            if (sqDist < minSqDist)
                minSqDist = sqDist;
        }

        return minSqDist;
    }

    return WorldPointSquareContainer::sqOutDistance(point);
}

// TRANSIT_MAP_PARTITION_20261126: below the map level the tree compares raw
// x/y (WorldPointSquare::IsIn, sqOutDistance, WorldPointContainer). For a
// point on another map that put Deeprun Tram (369) positions on map 0
// coordinates: every destination landed in a 5000y+ band and its "nearest"
// points were the ones nearest to that false spot (live: 959-1812y real
// distance reported in band 5000-10000). Same-map points are unchanged.
// Otherwise the cheapest transfer to one of the destination's maps is used:
// the nearest points to its arrival portal, banded by portal route length.
std::pair<uint32, std::vector<WorldPosition*>> WorldWpSquare::GetClosestPartition(const WorldPosition& point, const std::vector<uint32>& distancePartitions) const
{
    if (OnMap(point) || distancePartitions.empty())
        return WorldPointSquareContainer::GetClosestPartition(point, distancePartitions);

    uint32 bestMap = 0;
    WorldPosition bestPortal;
    float bestToPortal = 0.0f;
    float bestSqTotal = FLT_MAX;
    for (uint32 const mapId : GetSubSquareIds())
    {
        MapWpSquare const& square = GetSubSquare(mapId);
        for (auto const& [portal, sqToPortal] : sTravelMgr.sqMapTransDistances(point, mapId))
        {
            float const sqTotal = quest_travel_selection::RouteSqDistance(sqToPortal, 0.0f, square.sqDistance(portal));
            if (sqTotal < bestSqTotal)
            {
                bestSqTotal = sqTotal;
                bestMap = mapId;
                bestPortal = portal;
                bestToPortal = sqToPortal > 0.0f ? std::sqrt(sqToPortal) : 0.0f;
            }
        }
    }

    // No transfer reaches this destination: previous behaviour.
    if (bestSqTotal == FLT_MAX)
        return WorldPointSquareContainer::GetClosestPartition(point, distancePartitions);

    std::pair<uint32, std::vector<WorldPosition*>> range = GetSubSquare(bestMap).GetClosestPartition(bestPortal, distancePartitions);
    if (range.second.empty())
        return WorldPointSquareContainer::GetClosestPartition(point, distancePartitions);

    float minDist = FLT_MAX;
    for (WorldPosition* p : range.second)
        minDist = std::min(minDist, bestToPortal + std::sqrt(bestPortal.sqDistance2d(*p)));

    // Same band rule as WorldPointContainer::GetClosestPartition (last band catches all).
    float const sqMin = minDist * minDist;
    for (uint32 const partition : distancePartitions)
    {
        uint32 const sqPartition = partition * partition;
        if (partition == distancePartitions.back() || sqMin < float(sqPartition))
        {
            range.first = sqPartition;
            break;
        }
    }

    return range;
}

uint32 WorldWpSquare::ClosestMapId(const WorldPosition& point) const
{
    uint32 closetMapId = 999;
    float minsqDistance = FLT_MAX;
    for (auto& mapId : GetSubSquareIds())
    {
        float sqDistance = GetSubSquare(mapId).sqDistance(point);

        if (sqDistance < minsqDistance)
        {
            closetMapId = mapId;
            minsqDistance = sqDistance;
        }
    }

    return closetMapId;
}