#pragma once
// TRAVEL_GRAPH_REPAIR_20261031 (G2) - dock point for a vessel stop.
//
// Root cause it replaces: TravelNodeMap::makeDockNode() searches with
// ClosestCorrectPoint(20 yd, 1 yd height). A ship stop sits on the water
// (z ~ 0) and a pier deck is 4-8 yd higher; a zeppelin stop is ~17 yd above
// its tower platform. When that narrow search fails no dock is made and
// nothing is logged; the vessel node is then reachable only as the "nearest
// node" of whoever stands within 20 yd of it (the orphan start node that
// started the Aerie Peak death loops).
//
// Search: ground polygons only (no water, steep slope, magma, slime) within
// <radius> yd (2D) of the stop and between stop.z-20 and stop.z+10, nearest
// first. <accept> lets the server reject points under liquid (seabed); the
// offline proof passes a pure z-window. Detour only - shared with the proof.

#include "TravelNavBuilder.h"
#include <functional>

namespace TravelNav
{
    inline bool SnapDock(dtNavMeshQuery const* q, Pt const& stop, float radius, Pt& out, float& dist2d,
                         std::function<bool(Pt const&)> const& accept = nullptr)
    {
        if (!q || !q->getAttachedNavMesh())
            return false;

        dtQueryFilter f;
        f.setIncludeFlags(TN_NAV_GROUND);
        f.setExcludeFlags(TN_NAV_WATER | TN_NAV_STEEP | TN_NAV_MAGMA | TN_NAV_SLIME);

        float const zLow = stop.z - 20.0f, zHigh = stop.z + 10.0f;
        float center[3] = { stop.y, (zLow + zHigh) * 0.5f, stop.x };
        float ext[3] = { radius, (zHigh - zLow) * 0.5f, radius };

        static const int MAXPOLYS = 512;
        dtPolyRef polys[MAXPOLYS];
        int n = 0;
        if (dtStatusFailed(q->queryPolygons(center, ext, &f, polys, &n, MAXPOLYS)) || n == 0)
            return false;

        bool found = false;
        float best = radius + 1.0f;
        float sp[3] = { stop.y, stop.z, stop.x };
        for (int i = 0; i < n; ++i)
        {
            float cp[3];
            if (dtStatusFailed(q->closestPointOnPoly(polys[i], sp, cp, nullptr)))
                continue;
            Pt p{ cp[2], cp[0], cp[1] };
            if (p.z < zLow || p.z > zHigh)
                continue;
            float d = Dist2d(p, stop);
            if (d > radius || d >= best)
                continue;
            if (accept && !accept(p))
                continue;
            best = d; out = p; found = true;
        }
        if (found)
            dist2d = best;
        return found;
    }
}
