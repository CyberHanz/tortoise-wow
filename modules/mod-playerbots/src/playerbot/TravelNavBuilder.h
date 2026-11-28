#pragma once
// TRAVEL_GRAPH_REPAIR_20261031 (G1)
//
// Unit-less walk-path builder for the travel graph.
//
// Root cause it replaces: TravelNode::buildPath(endNode, nullptr) reaches
// WorldPosition::getPathFromPath(path, nullptr), which builds a
// PathFinder(mapId, instanceId). The core's PathInfo::calculate() returns
// PATHFIND_NOPATH whenever it has no source unit (PathFinder.cpp, both
// calculate() overloads). Every node added at runtime - transport docks from
// generateMissingTransportNodes(), manual nodes, any regenerated node - therefore
// got 0 walk links, and because the node store then marks them "linked" they
// were never retried. The isolated Org-TB, Org-Kargath, Windrunner and
// Stormwind-ship docks are exactly those nodes.
//
// This header depends on Detour only, so the same code is compiled by the
// server and by the offline regression proof (tests/nav_proof.cpp) that runs it
// against the real .mmtile files.
//
// Filter: the bot's own walking filter - ground and water, never steep slopes
// (BOT_STEEP_SLOPES_C1_20261002: machine-driven players may not climb them),
// magma or slime.

#include "DetourNavMesh.h"
#include "DetourNavMeshQuery.h"
#include "DetourCommon.h"

#include <cmath>
#include <vector>

namespace TravelNav
{
    // Same values as MoveMapSharedDefines.h NavTerrain (kept local so the
    // offline proof needs no core headers; static_assert in TravelNode.cpp).
    enum : unsigned short
    {
        TN_NAV_GROUND = 0x01,
        TN_NAV_MAGMA  = 0x02,
        TN_NAV_SLIME  = 0x04,
        TN_NAV_WATER  = 0x08,
        TN_NAV_STEEP  = 0x10,
    };

    struct Pt { float x, y, z; };          // world coordinates (x, y, z)

    struct Result
    {
        bool complete = false;
        std::vector<Pt> points;             // straight-path corners, world coords
        float length = 0.f;
        float startSnap = 0.f;              // distance node -> navmesh, start
        float endSnap = 0.f;                // distance node -> navmesh, end
        const char* reason = "";
    };

    inline void MakeFilter(dtQueryFilter& f)
    {
        f.setIncludeFlags(TN_NAV_GROUND | TN_NAV_WATER);
        f.setExcludeFlags(TN_NAV_STEEP | TN_NAV_MAGMA | TN_NAV_SLIME);
    }

    // Nearest walkable polygon. Rejects a poly far above the point (core
    // FindWalkPoly rule: >3 yd above means a roof/bridge, not the floor).
    inline dtPolyRef Snap(dtNavMeshQuery const* q, dtQueryFilter const& f, Pt const& p,
                          float hExt, float vExt, float* out /*detour yzx*/)
    {
        float pt[3] = { p.y, p.z, p.x };
        float ext[3] = { hExt, vExt, hExt };
        dtPolyRef ref = 0;
        if (dtStatusFailed(q->findNearestPoly(pt, ext, &f, &ref, out)) || !ref)
            return 0;
        if (out[1] > p.z + 3.0f)
            return 0;
        return ref;
    }

    inline float Dist2d(Pt const& a, Pt const& b) { return std::hypot(a.x - b.x, a.y - b.y); }

    // Build a walk path from start to end on one map.
    //   maxSnap     : horizontal search radius to put each node on the mesh
    //   maxSegments : findPath restarts (each limited by the query node pool)
    //   arriveDist  : the last point must be this close (2D) to the end node
    inline Result Build(dtNavMeshQuery const* q, Pt const& start, Pt const& end,
                        float maxSnap = 5.0f, int maxSegments = 12, float arriveDist = 3.0f,
                        dtQueryFilter const* walkFilter = nullptr)
    {
        Result r;
        if (!q || !q->getAttachedNavMesh()) { r.reason = "no_navmesh"; return r; }

        // Instance corpse-entrance checks use the native instance walk filter.
        // Existing graph callers retain their original terrain policy.
        dtQueryFilter defaultFilter;
        MakeFilter(defaultFilter);
        dtQueryFilter const& f = walkFilter ? *walkFilter : defaultFilter;

        float sp[3], ep[3];
        dtPolyRef s = Snap(q, f, start, maxSnap, 10.0f, sp);
        dtPolyRef e = Snap(q, f, end, maxSnap, 10.0f, ep);
        if (!s) { r.reason = "start_offmesh"; return r; }
        if (!e) { r.reason = "end_offmesh"; return r; }

        r.startSnap = std::hypot(sp[2] - start.x, sp[0] - start.y);
        r.endSnap = std::hypot(ep[2] - end.x, ep[0] - end.y);

        static const int MAXP = 1024;
        std::vector<dtPolyRef> polys(MAXP);
        std::vector<float> straight(MAXP * 3);
        std::vector<unsigned char> sflags(MAXP);
        std::vector<dtPolyRef> srefs(MAXP);

        r.points.push_back(start);
        dtPolyRef cur = s;
        float cp[3]; dtVcopy(cp, sp);

        for (int seg = 0; seg < maxSegments; ++seg)
        {
            int np = 0;
            dtStatus st = q->findPath(cur, e, cp, ep, &f, polys.data(), &np, MAXP);
            if (dtStatusFailed(st) || np == 0) { r.reason = "findpath_failed"; return r; }

            float target[3];
            bool reached = polys[np - 1] == e;
            if (reached)
                dtVcopy(target, ep);
            else if (dtStatusFailed(q->closestPointOnPoly(polys[np - 1], ep, target, nullptr)))
            { r.reason = "partial_no_point"; return r; }

            int ns = 0;
            if (dtStatusFailed(q->findStraightPath(cp, target, polys.data(), np, straight.data(),
                                                    sflags.data(), srefs.data(), &ns, MAXP)) || ns == 0)
            { r.reason = "straight_failed"; return r; }

            for (int i = 1; i < ns; ++i)
            {
                Pt p{ straight[i * 3 + 2], straight[i * 3 + 0], straight[i * 3 + 1] };
                Pt const& last = r.points.back();
                r.length += std::sqrt((p.x - last.x) * (p.x - last.x) + (p.y - last.y) * (p.y - last.y) + (p.z - last.z) * (p.z - last.z));
                r.points.push_back(p);
            }

            if (reached)
            {
                Pt const& last = r.points.back();
                if (Dist2d(last, end) > arriveDist + r.endSnap || std::fabs(last.z - end.z) > 6.0f)
                { r.reason = "arrive_too_far"; return r; }
                if (Dist2d(last, end) > 0.5f)
                {
                    r.length += Dist2d(last, end);
                    r.points.push_back(end);
                }
                r.complete = true;
                r.reason = "ok";
                return r;
            }

            // Partial: continue from the closest reached polygon, but only if
            // we actually advanced (otherwise the goal is not connected).
            float before = std::hypot(cp[2] - end.x, cp[0] - end.y);
            float after = std::hypot(target[2] - end.x, target[0] - end.y);
            if (after > before - 1.0f) { r.reason = "disconnected"; return r; }
            cur = polys[np - 1];
            dtVcopy(cp, target);
        }
        r.reason = "too_long";
        return r;
    }

    // Extra points every <step> yards between the straight-path corners, each
    // put back on the navmesh (heights of a straight line are not the floor).
    // A two-point path would also be rejected by TravelNode::buildPath ("very
    // small path, probably flying").
    inline std::vector<Pt> DensifyOnMesh(dtNavMeshQuery const* q, std::vector<Pt> const& pts, float step)
    {
        if (pts.size() < 2 || step <= 0.0f || !q)
            return pts;

        dtQueryFilter f;
        MakeFilter(f);

        std::vector<Pt> out;
        out.push_back(pts.front());
        for (size_t i = 1; i < pts.size(); ++i)
        {
            Pt const& a = pts[i - 1];
            Pt const& b = pts[i];
            float const d = Dist2d(a, b);
            int const n = int(d / step);
            for (int k = 1; k <= n; ++k)
            {
                float const t = k * step / d;
                if (t >= 1.0f)
                    break;
                Pt p{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
                float in[3] = { p.y, p.z, p.x };
                float ext[3] = { 2.0f, 8.0f, 2.0f };
                float np[3];
                dtPolyRef ref = 0;
                if (dtStatusSucceed(q->findNearestPoly(in, ext, &f, &ref, np)) && ref)
                    p.z = np[1];
                out.push_back(p);
            }
            out.push_back(b);
        }
        return out;
    }
}
