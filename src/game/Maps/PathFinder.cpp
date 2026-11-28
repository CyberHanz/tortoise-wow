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

#include "MoveMap.h"
#include "ArchitectureDiagnostics.h"
#include "GridMap.h"
#include "Creature.h"
#include "PathFinder.h"
#include "UcRouteDiag.h"
#include "BgAiMeasure.h" // AI_BATCH_PROFILE_20261105
#include "Log.h"
#include "Map.h"
#include "Transport.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SwimTerrainGuard.h" // SWIM_TERRAIN_GUARD_20261026

#include <algorithm> // SWIM_TERRAIN_GUARD_20261026: std::max
#include <array>
#include <atomic>
#include <tuple>

#include "Detour/Include/DetourCommon.h"

// Distance to target
#define SMOOTH_PATH_SLOP 0.4f
// Distance between path steps
#define SMOOTH_PATH_STEP_SIZE 2.0f


using restricted_movement_t = std::tuple<uint32, uint32, uint32>; // map id, area id, zone id

auto NoMovementAreas = make_array<restricted_movement_t>(
    std::make_tuple(1u, 5122u, 5121u), // The Shallow Strand, Tel'Abim
    std::make_tuple(1u, 5128u, 5121u), // Jagged Isles, Tel'Abim
    std::make_tuple(1u, 5129u, 5121u) // The Washing Shore, Tel'Abim
);

// BOT_STEEP_SLOPES_C1_20261002: see PathFinder.h. Read once per PathInfo.
static std::atomic<bool> s_machineDrivenNoSteepSlopes{false};

// A machine-driven player whose position resolves to a steep polygon is moved
// to a non-steep polygon when one lies within this distance of that result.
// It keeps a unit that stands on the edge of normal ground from being started
// on the steep polygon next to it.
#define STEEP_START_TIE_DIST 1.0f

void PathInfo::SetMachineDrivenNoSteepSlopes(bool enable)
{
    s_machineDrivenNoSteepSlopes.store(enable, std::memory_order_relaxed);
}

bool PathInfo::IsMachineDrivenNoSteepSlopes()
{
    return s_machineDrivenNoSteepSlopes.load(std::memory_order_relaxed);
}

// SWIM_TERRAIN_GUARD_20261026: see PathFinder.h and SwimTerrainGuard.h.
static std::atomic<PathInfo::SwimTerrainGuardPredicate> s_swimTerrainGuard{nullptr};

void PathInfo::SetSwimTerrainGuard(SwimTerrainGuardPredicate predicate)
{
    s_swimTerrainGuard.store(predicate, std::memory_order_relaxed);
}

bool PathInfo::swimTerrainGuardActive() const
{
    if (!m_sourceUnit || m_transport || m_sourceUnit->GetTransport())
        return false;
    if (m_swimGuardState == 0)
    {
        SwimTerrainGuardPredicate const predicate = s_swimTerrainGuard.load(std::memory_order_relaxed);
        m_swimGuardState = (predicate && m_sourceUnit->IsPlayer() && predicate(m_sourceUnit)) ? 2 : 1;
    }
    return m_swimGuardState == 2;
}

// Check the terrain floor with native WMO-liquid validation for buried samples.
// FindCollisionModel still checks solid model geometry at the call sites.
bool PathInfo::swimLineCutsTerrain(Vector3 const& from, Vector3 const& to) const
{
    TerrainInfo const* terrain = m_sourceUnit ? m_sourceUnit->GetTerrain() : nullptr;
    if (!terrain)
        return false;
    return SwimTerrainGuard::CutsTerrain(from.x, from.y, from.z, to.x, to.y, to.z,
        [terrain](float x, float y, float z) { return terrain->GetSwimGuardGround(x, y, z); });
}

// Swim up, along the water surface, and down again: the route a player swims
// over a sandbank. Built only after the straight line was declined. Each leg
// is checked against the heightmap and the vmap models; no navmesh query.
bool PathInfo::buildSurfaceSwimPath(Vector3 const& start, Vector3 const& end)
{
    TerrainInfo const* terrain = m_sourceUnit ? m_sourceUnit->GetTerrain() : nullptr;
    Map* map = m_sourceUnit ? m_sourceUnit->GetMap() : nullptr;
    if (!terrain || !map)
        return false;

    GridMapLiquidData startLiquid, endLiquid;
    if (!terrain->IsSwimmable(start.x, start.y, start.z, 1.5f, &startLiquid) ||
        !terrain->IsSwimmable(end.x, end.y, end.z, 1.5f, &endLiquid))
        return false;

    // One yard under the surface, never below the end points themselves.
    Vector3 up(start.x, start.y, std::max(start.z, startLiquid.level - 1.0f));
    Vector3 over(end.x, end.y, std::max(end.z, endLiquid.level - 1.0f));

    Vector3 const legs[4] = { start, up, over, end };
    for (int i = 0; i < 3; ++i)
    {
        if ((legs[i + 1] - legs[i]).squaredLength() < 0.01f)
            continue;
        if (swimLineCutsTerrain(legs[i], legs[i + 1]) ||
            map->FindCollisionModel(legs[i].x, legs[i].y, legs[i].z, legs[i + 1].x, legs[i + 1].y, legs[i + 1].z))
            return false;
    }

    clear();
    m_pathPoints.push_back(start);
    for (int i = 1; i < 4; ++i)
        if ((legs[i] - m_pathPoints.back()).squaredLength() >= 0.01f)
            m_pathPoints.push_back(legs[i]);
    if (m_pathPoints.size() < 2)
        return false;
    setActualEndPosition(end);
    m_type = PathType(PATHFIND_NORMAL | PATHFIND_UNDERWATER);
    return true;
}

////////////////// PathInfo //////////////////
PathInfo::PathInfo(const Unit* owner) :
    m_polyLength(0), m_type(PATHFIND_BLANK), m_useStraightPath(false), m_forceDestination(false),
    m_pointPathLimit(MAX_POINT_PATH_LENGTH), m_transport(nullptr), m_sourceUnit(owner),
    m_navMesh(nullptr), m_navMeshQuery(nullptr), m_targetAllowedFlags(0),
    m_machineDrivenNoSteep(false), m_smoothPathStalled(false),
    m_swimGuardState(0), m_swimTerrainGuardHit(false) // SWIM_TERRAIN_GUARD_20261026
{
    //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathFinder::PathInfo for %u \n", m_sourceUnit->GetGUIDLow());
    createFilter();
}


PathInfo::~PathInfo()
{
    //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathInfo::~PathInfo() for %u \n", m_sourceUnit->GetGUID());
}

void PathInfo::ResetForNewRequest()
{
    clear();
    m_type = PATHFIND_BLANK;
    m_useStraightPath = false;
    m_forceDestination = false;
    m_pointPathLimit = MAX_POINT_PATH_LENGTH;
    m_startPosition = m_endPosition = m_actualEndPosition = Vector3(0.f, 0.f, 0.f);
    m_transport = nullptr;
    m_navMesh = nullptr;
    m_navMeshQuery = nullptr;
    m_targetAllowedFlags = 0;
    m_smoothPathStalled = false;
    m_swimGuardState = 0;          // SWIM_TERRAIN_GUARD_20261026
    m_swimTerrainGuardHit = false;
    createFilter();
}

void PathInfo::setPathLengthLimit(float dist)
{
    m_pointPathLimit = std::min<uint32>(MAX_POINT_PATH_LENGTH, uint32(dist / SMOOTH_PATH_STEP_SIZE));
}

bool PathInfo::calculate(float destX, float destY, float destZ, bool forceDest, bool offsets)
{
    // The map/instance compatibility constructor has no Unit owner.
    if (!m_sourceUnit)
    {
        m_type = PATHFIND_NOPATH;
        m_pathPoints.clear();
        return false;
    }

    float x, y, z;
    m_sourceUnit->GetSafePosition(x, y, z, m_transport);

    return calculate(Vector3(x, y, z), Vector3(destX, destY, destZ), forceDest, offsets);
}

bool PathInfo::calculate(Vector3 const& start, Vector3 dest, bool forceDest, bool offsets)
{
    // NOPATH, not INCOMPLETE: callers may inspect the last point of partial paths.
    if (!m_sourceUnit)
    {
        m_type = PATHFIND_NOPATH;
        m_pathPoints.clear();
        return false;
    }

    TurtleDiagnostics::Scope diagnosticPath(TurtleDiagnostics::Path);
    BgAi::Scope bgPath(BgAi::Cat::Path); // AI_BATCH_PROFILE_20261105
    // A m_navMeshQuery object is not thread safe, but a same PathInfo can be shared between threads.
    // So need to get a new one.
    MMAP::MMapManager* mmap = MMAP::MMapFactory::createOrGetMMapManager();
    if (m_transport)
    {
        if (!offsets)
            m_transport->CalculatePassengerOffset(dest.x, dest.y, dest.z);

        m_navMeshQuery = mmap->GetModelNavMeshQuery(m_transport->GetDisplayId());
    }
    else
        m_navMeshQuery = mmap->GetNavMeshQuery(m_sourceUnit->GetMapId());

    m_navMesh = m_navMeshQuery ? m_navMeshQuery->getAttachedNavMesh() : nullptr;

    m_pathPoints.clear();

    Vector3 oldDest = getEndPosition();
    setEndPosition(dest);
    setStartPosition(start);

    m_forceDestination = forceDest;
    m_type = PATHFIND_BLANK;

    //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathFinder::calculate() for %u \n", m_sourceUnit->GetGUIDLow());

    // make sure navMesh works - we can run on map w/o mmap
    // check if the start and end point have a .mmtile loaded (can we pass via not loaded tile on the way?)
    if (!m_navMesh || !m_navMeshQuery || m_sourceUnit->HasUnitState(UNIT_STAT_IGNORE_PATHFINDING) ||
            !HaveTiles(start) || !HaveTiles(dest))
    {
        uc_route_diag::Note("native_bypass=mesh_query_tiles_or_ignore_pathfinding");
        BuildShortcut();
        m_type = PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH);
        return true;
    }

    updateFilter();

    // check if destination moved - if not we can optimize something here
    // we are following old, precalculated path?
    float dist = m_sourceUnit->GetObjectBoundingRadius();
    if (inRange(oldDest, dest, dist, dist) && m_pathPoints.size() > 2)
    {
        // our target is not moving - we just coming closer
        // we are moving on precalculated path - enjoy the ride
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathFinder::calculate:: precalculated path\n");
        m_pathPoints.erase(m_pathPoints.begin());
        return false;
    }
    else
    {
        // BOT_STEEP_SLOPES_C1_20261002: a machine-driven player never plans
        // across NAV_STEEP_SLOPES on the map navmesh. Added for this request
        // only and restored afterwards, so the filter a caller configured
        // (ExcludeSteepSlopes) is left exactly as it was and a later request
        // on a transport navmesh is not affected.
        unsigned short const savedExcludeFlags = m_filter.getExcludeFlags();
        if (noSteepSlopes())
            m_filter.setExcludeFlags(savedExcludeFlags | NAV_STEEP_SLOPES);

        // target moved, so we need to update the poly path
        BuildPolyPath(start, dest);

        m_filter.setExcludeFlags(savedExcludeFlags);

        if (m_type & PATHFIND_NOPATH)
        {
            const Unit* owner = m_sourceUnit; // to pull into lambda without pulling in the full member.

            bool ignoreMmaps = std::find_if(std::begin(NoMovementAreas), std::end(NoMovementAreas), [owner](const restricted_movement_t& t)
                {
                    const auto& [mapId, areaId, zoneId] = t;

                    uint32 ownerZoneId = 0, ownerAreaId = 0;
                    owner->GetZoneAndAreaId(ownerZoneId, ownerAreaId);

                    if (owner->GetMapId() == mapId && ownerZoneId == zoneId && ownerAreaId == areaId)
                        return true;

                    return false;
                }) != std::end(NoMovementAreas);

            if (ignoreMmaps)
            {
                BuildShortcut();
                m_type = PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH);
                return true;
            }

            // BOT_STEEP_SLOPES_C1_20261002: a NOPATH result carries the
            // two-point shortcut start -> destination, and
            // MoveSplineInit::MoveTo follows whatever points it is given.
            // Under the steep rule that line is not offered: the result stays
            // NOPATH and its points do not move the unit (same form as
            // UpdateForMelee uses for "no movement needed").
            if (noSteepSlopes())
            {
                m_pathPoints.resize(2);
                m_pathPoints[0] = getStartPosition();
                m_pathPoints[1] = getStartPosition();
            }
        }
        return true;
    }
}

dtPolyRef PathInfo::FindWalkPoly(dtNavMeshQuery const* query, float const* pointYZX, dtQueryFilter const& filter, float* closestPointYZX, float zSearchDist)
{
    ASSERT(query);

    // WARNING : Nav mesh coords are Y, Z, X (and not X, Y, Z)
    float extents[3] = {5.0f, zSearchDist, 5.0f};
    dtPolyRef polyRef;

    // Default recastnavigation method
    if (dtStatusFailed(query->findNearestPoly(pointYZX, extents, &filter, &polyRef, closestPointYZX)))
    {
        uc_route_diag::Note("poly_lookup=detour_failure");
        return 0;
    }
    uc_route_diag::Note("poly_lookup ref=%llu dz=%.2f height_limit=3", static_cast<unsigned long long>(polyRef), polyRef ? closestPointYZX[1] - pointYZX[1] : 0.0f);
    // Do not select points over player pos
    if (closestPointYZX[1] > pointYZX[1] + 3.0f)
    {
        uc_route_diag::Note("reject=poly_above_3yd");
        return 0;
    }
    return polyRef;
}

dtPolyRef PathInfo::getPolyByLocation(const float* point, float *distance, uint32 allowedFlags, uint32 excludeFlags)
{
    float closestPoint[VERTEX_SIZE] = {0.0f, 0.0f, 0.0f};
    dtQueryFilter filter;
    filter.setIncludeFlags(m_filter.getIncludeFlags() | allowedFlags);
    filter.setExcludeFlags(excludeFlags); // 0 (the dtQueryFilter default) unless a caller asks
    dtPolyRef polyRef = FindWalkPoly(m_navMeshQuery, point, filter, closestPoint);
    if (polyRef != INVALID_POLYREF)
    {
        *distance = dtVdist(closestPoint, point);
        return polyRef;
    }
    return INVALID_POLYREF;
}

void PathInfo::BuildPolyPath(const Vector3 &startPos, const Vector3 &endPos)
{
    // *** getting start/end poly logic ***

    float distToStartPoly, distToEndPoly;
    float startPoint[VERTEX_SIZE] = {startPos.y, startPos.z, startPos.x};
    m_swimTerrainGuardHit = false; // SWIM_TERRAIN_GUARD_20261026
    float endPoint[VERTEX_SIZE] = {endPos.y, endPos.z, endPos.x};

    bool canSwimToDestination = m_sourceUnit->CanSwim() &&
        m_sourceUnit->GetTerrain()->IsSwimmable(startPos.x, startPos.y, startPos.z) &&
        m_sourceUnit->GetTerrain()->IsSwimmable(endPos.x, endPos.y, endPos.z);

    // SWIM_TERRAIN_GUARD_20261026: both ends are water, but the straight line
    // between them may run under a sandbank or the shelf (FindCollisionModel
    // below only knows vmap models, not the ADT heightmap). For a guarded unit
    // that line is not used; the navmesh path below follows the floor instead.
    // Only evaluated when the swim shortcut would be taken (no cost otherwise).
    if (canSwimToDestination && swimTerrainGuardActive() && swimLineCutsTerrain(startPos, endPos))
    {
        m_swimTerrainGuardHit = true;
        if (buildSurfaceSwimPath(startPos, endPos))
            return;
        canSwimToDestination = false;
    }

    // First case : easy flying / swimming
    if (canSwimToDestination || m_sourceUnit->CanFly())
    {
        bool const ucCollision = m_sourceUnit->GetMap()->FindCollisionModel(startPos.x, startPos.y, startPos.z, endPos.x, endPos.y, endPos.z);
        uc_route_diag::Note("native_collision blocked=%u", unsigned(ucCollision));
        if (!ucCollision)
        {
            if (canSwimToDestination)
                BuildUnderwaterPath();
            else
            {
                BuildShortcut();
                m_type = PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH | PATHFIND_FLYPATH);
            }
            return;
        }
        else if (m_sourceUnit->CanFly())
            m_forceDestination = true;
    }
    dtPolyRef startPoly = getPolyByLocation(startPoint, &distToStartPoly);
    // BOT_STEEP_SLOPES_C1_20261002: the destination has to be on ground the
    // search may use. The start is resolved as before: a unit that already
    // stands on a steep polygon must be able to leave it.
    dtPolyRef endPoly = getPolyByLocation(endPoint, &distToEndPoly, m_targetAllowedFlags,
        noSteepSlopes() ? NAV_STEEP_SLOPES : 0);

    // Detour never filters the start polygon, only the polygons entered from
    // it. From a steep start the search can therefore step onto an adjacent
    // non-steep polygon and nowhere else.
    bool startOnSteep = false;
    if (noSteepSlopes() && startPoly != INVALID_POLYREF)
    {
        unsigned short startFlags = 0;
        if (dtStatusSucceed(m_navMesh->getPolyFlags(startPoly, &startFlags)) && (startFlags & NAV_STEEP_SLOPES))
        {
            float distToNormalPoly = 0.0f;
            dtPolyRef normalPoly = getPolyByLocation(startPoint, &distToNormalPoly, 0, NAV_STEEP_SLOPES);
            if (normalPoly != INVALID_POLYREF && distToNormalPoly <= distToStartPoly + STEEP_START_TIE_DIST)
            {
                // STEEP_START_TIE_FIX_20261121: a dry non-steep micro-pocket
                // whose only navmesh links are steep is a dead end under
                // ExcludeSteepSlopes (findPath stays on that one polygon).
                // Keep the steep start so the search can leave onto its
                // non-steep neighbours — the native leaky-start behaviour.
                // Swimmers still take the tie so GHOST_STEEP_START_POCKET can
                // recover a lake-bed pocket via a validated surface swim.
                // Neighbour acceptance matches dtQueryFilter::passFilter
                // (flags only): valid off-mesh exits count the same as ground.
                bool hasUsableNonSteepNeighbour = false;
                {
                    auto navRead = m_navMesh->acquireRead();
                    const dtMeshTile* tile = nullptr;
                    const dtPoly* poly = nullptr;
                    if (dtStatusSucceed(m_navMesh->getTileAndPolyByRef(normalPoly, &tile, &poly)))
                    {
                        for (unsigned int l = poly->firstLink; l != DT_NULL_LINK; l = tile->links[l].next)
                        {
                            dtPolyRef const neighbour = tile->links[l].ref;
                            if (!neighbour)
                                continue;
                            unsigned short neighbourFlags = 0;
                            if (dtStatusFailed(m_navMesh->getPolyFlags(neighbour, &neighbourFlags)))
                                continue;
                            // Same test as dtQueryFilter::passFilter() under the
                            // steep-exclusion filter already applied in calculate().
                            // Do not require DT_POLYTYPE_GROUND: findPath also
                            // expands onto off-mesh connections that pass flags.
                            if (neighbourFlags & NAV_STEEP_SLOPES)
                                continue;
                            if (!(neighbourFlags & m_filter.getIncludeFlags()) ||
                                (neighbourFlags & m_filter.getExcludeFlags()))
                                continue;
                            const dtMeshTile* neighbourTile = nullptr;
                            const dtPoly* neighbourPoly = nullptr;
                            if (dtStatusFailed(m_navMesh->getTileAndPolyByRef(neighbour, &neighbourTile, &neighbourPoly)))
                                continue;
                            hasUsableNonSteepNeighbour = true;
                            break;
                        }
                    }
                }
                bool const swimmingStart = m_sourceUnit->CanSwim() && m_sourceUnit->IsInWater() &&
                    m_sourceUnit->GetTerrain() &&
                    m_sourceUnit->GetTerrain()->IsSwimmable(startPos.x, startPos.y, startPos.z);
                if (hasUsableNonSteepNeighbour || swimmingStart)
                {
                    startPoly = normalPoly;
                    distToStartPoly = distToNormalPoly;
                }
                else
                {
                    startOnSteep = true;
                    uc_route_diag::Note("steep_start_tie rejected=dead_end_nonsteep");
                }
            }
            else
                startOnSteep = true;
        }
    }

    uc_route_diag::Note("native_polys start=%llu end=%llu steep_start=%u", static_cast<unsigned long long>(startPoly), static_cast<unsigned long long>(endPoly), unsigned(startOnSteep));
    // we have a hole in our mesh
    // make shortcut path and mark it as NOPATH ( with flying exception )
    // its up to caller how he will use this info
    if (startPoly == INVALID_POLYREF || endPoly == INVALID_POLYREF)
    {
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ BuildPolyPath :: (startPoly == 0 || endPoly == 0)\n");
        BuildShortcut();
        // Check for swimming or flying shortcut
        if ((startPoly == INVALID_POLYREF && m_sourceUnit->GetTerrain()->IsSwimmable(startPos.x, startPos.y, startPos.z)) ||
            (endPoly == INVALID_POLYREF && m_sourceUnit->GetTerrain()->IsSwimmable(endPos.x, endPos.y, endPos.z)))
            m_type = m_sourceUnit->CanSwim() ? PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH) : PATHFIND_NOPATH;
        else
            m_type = (m_sourceUnit->GetTypeId() == TYPEID_UNIT && ((Creature*)m_sourceUnit)->CanFly()) ? PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH | PATHFIND_FLYPATH) : PATHFIND_NOPATH;

        // SWIM_TERRAIN_GUARD_20261026: the swimmable shortcut over a mesh hole
        // is the same straight line. When it runs under the heightmap it is not
        // offered as such: the surface route when that is clear, otherwise
        // NOPATH with a path that does not move the unit (the form the steep
        // rule uses). A shortcut that stays in the water is unchanged.
        if (m_type == PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH) && swimTerrainGuardActive() &&
            m_pathPoints.size() == 2 && swimLineCutsTerrain(m_pathPoints[0], m_pathPoints[1]))
        {
            m_swimTerrainGuardHit = true;
            Vector3 const from = m_pathPoints[0], to = m_pathPoints[1];
            if (!buildSurfaceSwimPath(from, to))
            {
                m_pathPoints[1] = m_pathPoints[0];
                m_type = PATHFIND_NOPATH;
            }
        }
        return;
    }

    // we may need a better number here
    bool farFromPoly = ((distToStartPoly > 7.0f) || (distToEndPoly > 7.0f));
    if (farFromPoly)
    {
        if (canSwimToDestination)
        {
            BuildUnderwaterPath();
            return;
        }

        if (m_sourceUnit->CanFly())
        {
            BuildShortcut();
            m_type = PathType(PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH);
            return;
        }

        float closestPoint[VERTEX_SIZE];
        if (dtStatusSucceed(m_navMeshQuery->closestPointOnPolyBoundary(endPoly, endPoint, closestPoint)))
        {
            dtVcopy(endPoint, closestPoint);
            setActualEndPosition(Vector3(endPoint[2], endPoint[0], endPoint[1]));
        }

        if (!(m_sourceUnit->CanSwim() && m_sourceUnit->GetTerrain()->IsSwimmable(m_actualEndPosition.x, m_actualEndPosition.y, m_actualEndPosition.z)))
            m_type = PATHFIND_INCOMPLETE;
    }

    // *** poly path generating logic ***

    // look for startPoly/endPoly in current path
    // TODO: we can merge it with getPathPolyByPosition() loop
    bool startPolyFound = false;
    bool endPolyFound = false;
    uint32 pathStartIndex = 0;
    uint32 pathEndIndex = 0;

    if (m_polyLength)
    {
        for (pathStartIndex = 0; pathStartIndex < m_polyLength; ++pathStartIndex)
        {
            // here to carch few bugs
            MANGOS_ASSERT(m_pathPolyRefs[pathStartIndex] != INVALID_POLYREF);

            if (m_pathPolyRefs[pathStartIndex] == startPoly)
            {
                startPolyFound = true;
                break;
            }
        }

        for (pathEndIndex = m_polyLength - 1; pathEndIndex > pathStartIndex; --pathEndIndex)
            if (m_pathPolyRefs[pathEndIndex] == endPoly)
            {
                endPolyFound = true;
                break;
            }
    }

    if (startPolyFound && endPolyFound)
    {
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ BuildPolyPath :: (startPolyFound && endPolyFound)\n");

        // we moved along the path and the target did not move out of our old poly-path
        // our path is a simple subpath case, we have all the data we need
        // just "cut" it out

        m_polyLength = pathEndIndex - pathStartIndex + 1;
        memmove(m_pathPolyRefs, m_pathPolyRefs + pathStartIndex, m_polyLength * sizeof(dtPolyRef));
    }
    else if (startPolyFound && !endPolyFound)
    {
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ BuildPolyPath :: (startPolyFound && !endPolyFound)\n");

        // we are moving on the old path but target moved out
        // so we have atleast part of poly-path ready

        m_polyLength -= pathStartIndex;

        // try to adjust the suffix of the path instead of recalculating entire length
        // at given interval the target cannot get too far from its last location
        // thus we have less poly to cover
        // sub-path of optimal path is optimal

        // take ~80% of the original length
        // TODO : play with the values here
        uint32 prefixPolyLength = uint32(m_polyLength * 0.8f + 0.5f);
        memmove(m_pathPolyRefs, m_pathPolyRefs + pathStartIndex, prefixPolyLength * sizeof(dtPolyRef));

        dtPolyRef suffixStartPoly = m_pathPolyRefs[prefixPolyLength - 1];

        // we need any point on our suffix start poly to generate poly-path, so we need last poly in prefix data
        float suffixEndPoint[VERTEX_SIZE];
        bool PosOverBody = false;
        if (dtStatusFailed(m_navMeshQuery->closestPointOnPoly(suffixStartPoly, endPoint, suffixEndPoint, &PosOverBody)))
        {
            // we can hit offmesh connection as last poly - closestPointOnPoly() don't like that
            // try to recover by using prev polyref
            --prefixPolyLength;
            suffixStartPoly = m_pathPolyRefs[prefixPolyLength - 1];
            if (dtStatusFailed(m_navMeshQuery->closestPointOnPoly(suffixStartPoly, endPoint, suffixEndPoint, &PosOverBody)))
            {
                // suffixStartPoly is still invalid, error state
                BuildShortcut();
                m_type = PATHFIND_NOPATH;
                return;
            }
        }

        // generate suffix
        uint32 suffixPolyLength = 0;
        dtStatus dtResult = m_navMeshQuery->findPath(
                                suffixStartPoly,    // start polygon
                                endPoly,            // end polygon
                                suffixEndPoint,     // start position
                                endPoint,           // end position
                                &m_filter,            // polygon search filter
                                m_pathPolyRefs + prefixPolyLength - 1,    // [out] path
                                (int*)&suffixPolyLength,
                                MAX_PATH_LENGTH - prefixPolyLength); // max number of polygons in output path

        if (!suffixPolyLength || dtStatusFailed(dtResult))
        {
            // this is probably an error state, but we'll leave it
            // and hopefully recover on the next Update
            // we still need to copy our preffix
            sLog.outError("%u's Path Build failed: 0 length path r=0x%x", m_sourceUnit->GetGUIDLow(), dtResult);
        }

        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++  m_polyLength=%u prefixPolyLength=%u suffixPolyLength=%u \n",m_polyLength, prefixPolyLength, suffixPolyLength);

        // new path = prefix + suffix - overlap
        m_polyLength = prefixPolyLength + suffixPolyLength - 1;
    }
    else
    {
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ BuildPolyPath :: (!startPolyFound && !endPolyFound)\n");

        // either we have no path at all -> first run
        // or something went really wrong -> we aren't moving along the path to the target
        // just generate new path

        // free and invalidate old path data
        clear();

        dtStatus dtResult = m_navMeshQuery->findPath(
                                startPoly,          // start polygon
                                endPoly,            // end polygon
                                startPoint,         // start position
                                endPoint,           // end position
                                &m_filter,           // polygon search filter
                                m_pathPolyRefs,     // [out] path
                                (int*)&m_polyLength,
                                MAX_PATH_LENGTH);   // max number of polygons in output path

        uc_route_diag::Note("detour_findPath status=0x%x polys=%u", unsigned(dtResult), m_polyLength);
        if (!m_polyLength || dtStatusFailed(dtResult))
        {
            // only happens if we passed bad data to findPath(), or navmesh is messed up
            sLog.outError("%u's Path Build failed: 0 length path. Result=0x%x", m_sourceUnit->GetGUIDLow(), dtResult);
            BuildShortcut();
            m_type = PATHFIND_NOPATH;
            return;
        }
    }

    // GHOST_STEEP_START_POCKET_20261120: a swimmer can be above a lake-bed
    // pocket enclosed by steep polygons. Never keep a fabricated steep seed:
    // use it only to locate an allowed exit, then join that exit through the
    // native, terrain/liquid/model-validated surface-swim path. The retained
    // navmesh corridor contains no newly admitted excluded terrain.
    PointsArray pocketSwimPrefix;
    float pocketStartPoint[VERTEX_SIZE];
    if (noSteepSlopes() && startPoly != INVALID_POLYREF && endPoly != INVALID_POLYREF && startPoly != endPoly &&
        m_polyLength == 1 && m_pathPolyRefs[0] == startPoly && m_sourceUnit->CanSwim() && m_sourceUnit->IsInWater() &&
        m_sourceUnit->GetTerrain()->IsSwimmable(startPos.x, startPos.y, startPos.z))
    {
        dtPolyRef steepNeighbours[8];
        uint32 steepCount = 0;
        unsigned short const seedExcludeFlags = m_filter.getExcludeFlags() & ~NAV_STEEP_SLOPES;
        {
            auto navRead = m_navMesh->acquireRead();
            const dtMeshTile* tile = nullptr;
            const dtPoly* poly = nullptr;
            if (dtStatusSucceed(m_navMesh->getTileAndPolyByRef(startPoly, &tile, &poly)))
            {
                for (unsigned int l = poly->firstLink; l != DT_NULL_LINK && steepCount < 8; l = tile->links[l].next)
                {
                    dtPolyRef const neighbour = tile->links[l].ref;
                    unsigned short neighbourFlags = 0;
                    if (neighbour && dtStatusSucceed(m_navMesh->getPolyFlags(neighbour, &neighbourFlags)) &&
                        (neighbourFlags & NAV_STEEP_SLOPES))
                    {
                        const dtMeshTile* neighbourTile = nullptr;
                        const dtPoly* neighbourPoly = nullptr;
                        if (dtStatusSucceed(m_navMesh->getTileAndPolyByRef(neighbour, &neighbourTile, &neighbourPoly)) &&
                            neighbourPoly->getType() == DT_POLYTYPE_GROUND &&
                            !(neighbourFlags & (NAV_MAGMA | NAV_SLIME) & ~m_filter.getIncludeFlags()) &&
                            (neighbourFlags & m_filter.getIncludeFlags()) != 0 &&
                            (neighbourFlags & seedExcludeFlags) == 0 &&
                            std::find(steepNeighbours, steepNeighbours + steepCount, neighbour) == steepNeighbours + steepCount)
                            steepNeighbours[steepCount++] = neighbour;
                    }
                }
            }
        }

        for (uint32 i = 0; i < steepCount; ++i)
        {
            float closest[VERTEX_SIZE];
            if (dtStatusFailed(m_navMeshQuery->closestPointOnPoly(steepNeighbours[i], startPoint, closest, nullptr)))
                continue;
            float const distToSteep = dtVdist(closest, startPoint);
            if (closest[1] > startPoint[1] || distToSteep > distToStartPoly + STEEP_START_TIE_DIST)
                continue;

            dtPolyRef retryPolys[MAX_PATH_LENGTH];
            uint32 retryLength = 0;
            dtStatus const retryResult = m_navMeshQuery->findPath(steepNeighbours[i], endPoly, startPoint, endPoint,
                &m_filter, retryPolys, (int*)&retryLength, MAX_PATH_LENGTH);
            if (dtStatusSucceed(retryResult) && retryLength > 1 && retryPolys[retryLength - 1] == endPoly)
            {
                // Preserve the native corridor's actual curve. A diagonal
                // between polygon vertices can cross a deep lookup hole and
                // resolve back to the pocket on the next movement request.
                float floorPath[MAX_POINT_PATH_LENGTH * VERTEX_SIZE];
                int floorCount = 0;
                bool const previousStall = m_smoothPathStalled;
                dtStatus const floorResult = findSmoothPath(startPoint, endPoint, retryPolys, retryLength,
                    floorPath, &floorCount, m_pointPathLimit);
                m_smoothPathStalled = previousStall;
                if (dtStatusFailed(floorResult) || floorCount < 2 ||
                    !(m_filter.getIncludeFlags() & NAV_WATER) || (m_filter.getExcludeFlags() & NAV_WATER))
                    continue;
                PointsArray prefix;
                Vector3 previous = startPos, lastEntry = startPos;
                float prefixLength = 0.0f;
                uint32 lastExit = 0;
                std::size_t prefixEnd = 0;
                for (int pointIndex = 1; pointIndex < floorCount; ++pointIndex)
                {
                    float const* floor = floorPath + pointIndex * VERTEX_SIZE;
                    Vector3 const swimEntry(floor[2], floor[0], startPos.z);
                    float const distance = (swimEntry - previous).length();
                    if (prefixLength + distance > SMOOTH_PATH_STEP_SIZE * 16.0f)
                        break;
                    if (distance < 0.01f)
                        continue;
                    bool waterOnly = true;
                    uint32 const samples = uint32(std::ceil(distance / SMOOTH_PATH_STEP_SIZE));
                    for (uint32 n = 0; n <= samples; ++n)
                    {
                        float const t = float(n) / samples;
                        Vector3 const point = previous + (swimEntry - previous) * t;
                        GridMapLiquidData liquid;
                        if (!m_sourceUnit->GetTerrain()->IsSwimmable(point.x, point.y, point.z, 1.5f, &liquid) ||
                            point.z >= liquid.level ||
                            (liquid.type_flags & (MAP_LIQUID_TYPE_MAGMA | MAP_LIQUID_TYPE_SLIME)))
                        {
                            waterOnly = false;
                            break;
                        }
                    }
                    uint32 const previousType = m_type;
                    bool const swam = waterOnly && !swimLineCutsTerrain(previous, swimEntry) &&
                        !m_sourceUnit->GetMap()->FindCollisionModel(previous.x, previous.y, previous.z,
                            swimEntry.x, swimEntry.y, swimEntry.z) && buildSurfaceSwimPath(previous, swimEntry);
                    m_polyLength = 1;
                    m_pathPolyRefs[0] = startPoly;
                    m_type = previousType;
                    if (!swam)
                        break;
                    // Level legs avoid rise-only prefixes after the native
                    // player water-depth clamp. Both the level and surface
                    // alternatives have passed native terrain/model checks.
                    if (prefix.empty())
                        prefix.push_back(previous);
                    prefix.push_back(swimEntry);
                    m_pathPoints.clear();
                    prefixLength += distance;
                    previous = swimEntry;
                    float floorDistance = 0.0f;
                    dtPolyRef const exitPoly = getPolyByLocation(floor, &floorDistance, 0, m_filter.getExcludeFlags());
                    auto const exit = std::find(retryPolys + 1, retryPolys + retryLength, exitPoly);
                    if (exit != retryPolys + retryLength && floorDistance <= 1.0f)
                    {
                        lastExit = uint32(exit - retryPolys);
                        lastEntry = swimEntry;
                        prefixEnd = prefix.size();
                    }
                }
                if (!prefixEnd || !lastExit)
                    continue;
                prefix.resize(prefixEnd);
                pocketSwimPrefix.swap(prefix);
                retryLength -= lastExit; // excluded seed/floor prefix is not retained
                memcpy(m_pathPolyRefs, retryPolys + lastExit, retryLength * sizeof(dtPolyRef));
                m_polyLength = retryLength;
                pocketStartPoint[0] = lastEntry.y;
                pocketStartPoint[1] = lastEntry.z;
                pocketStartPoint[2] = lastEntry.x;
                startOnSteep = false;
                distToStartPoly = 0.0f;
                break;
            }
        }
    }

    // BOT_STEEP_SLOPES_C1_20261002: the search did not leave the steep start
    // polygon, so it has no non-steep neighbour that leads anywhere nearer the
    // destination. Building a point path now would move the unit across that
    // polygon towards the destination, one steep polygon per request.
    uc_route_diag::Note("steep_check blocked=%u", unsigned(startOnSteep && m_polyLength <= 1));
    if (startOnSteep && m_polyLength <= 1)
    {
        BuildShortcut();
        m_type = PATHFIND_NOPATH;
        return;
    }

    uc_route_diag::Note("corridor reaches_end=%u polys=%u", unsigned(m_pathPolyRefs[m_polyLength - 1] == endPoly), m_polyLength);
    // by now we know what type of path we can get
    if (m_pathPolyRefs[m_polyLength - 1] == endPoly && !(m_type & (PATHFIND_INCOMPLETE | PATHFIND_NOPATH)))
        m_type = PATHFIND_NORMAL;
    else
        m_type = PATHFIND_INCOMPLETE;

    BuildPointPath(pocketSwimPrefix.empty() ? startPoint : pocketStartPoint, endPoint, distToStartPoly, distToEndPoly);
    if (!pocketSwimPrefix.empty() && !(m_type & PATHFIND_NOPATH))
    {
        std::size_t const first = !m_pathPoints.empty() &&
            (m_pathPoints.front() - pocketSwimPrefix.back()).squaredLength() < 0.01f ? 1 : 0;
        if (pocketSwimPrefix.size() + m_pathPoints.size() - first > m_pointPathLimit)
        {
            BuildShortcut();
            m_type = PATHFIND_NOPATH;
            return;
        }
        pocketSwimPrefix.insert(pocketSwimPrefix.end(), m_pathPoints.begin() + first, m_pathPoints.end());
        m_pathPoints.swap(pocketSwimPrefix);
    }
}

void PathInfo::BuildPointPath(const float *startPoint, const float *endPoint, float distToStartPoly, float distToEndPoly)
{
    // generate the point-path out of our up-to-date poly-path
    float pathPoints[MAX_POINT_PATH_LENGTH * VERTEX_SIZE];
    uint32 pointCount = 0;
    dtStatus dtResult = DT_FAILURE;
    if (m_useStraightPath)
    {
        dtResult = m_navMeshQuery->findStraightPath(
                       startPoint,         // start position
                       endPoint,           // end position
                       m_pathPolyRefs,     // current path
                       m_polyLength,       // lenth of current path
                       pathPoints,         // [out] path corner points
                       nullptr,               // [out] flags
                       nullptr,               // [out] shortened path
                       (int*)&pointCount,
                       m_pointPathLimit);   // maximum number of points/polygons to use
    }
    else
    {
        dtResult = findSmoothPath(
                       startPoint,         // start position
                       endPoint,           // end position
                       m_pathPolyRefs,     // current path
                       m_polyLength,       // length of current path
                       pathPoints,         // [out] path corner points
                       (int*)&pointCount,
                       m_pointPathLimit);    // maximum number of points
    }

    uc_route_diag::Note("point_path status=0x%x points=%u stalled=%u", unsigned(dtResult), pointCount, unsigned(m_smoothPathStalled));
    // SMOOTH_STALL_FALLBACK_20261014: findSmoothPath() can run out of points
    // without reaching the end when moveAlongSurface() keeps sliding against
    // a portal corner or alternates between two overlapping tile-seam layers.
    // The poly corridor itself is valid in that case. Only then, and only for
    // that corridor, use the straight (corner) path instead of a shortcut.
    if (!m_useStraightPath && m_smoothPathStalled && (pointCount < 2 || dtStatusFailed(dtResult)))
    {
        uint32 straightCount = 0;
        if (BuildStraightPathFallback(startPoint, endPoint, pathPoints, straightCount))
        {
            pointCount = straightCount;
            dtResult = DT_SUCCESS;
        }
    }

    if (pointCount < 2 || dtStatusFailed(dtResult))
    {
        // only happens if pass bad data to findStraightPath or navmesh is broken
        // single point paths can be generated here
        // TODO : check the exact cases
        //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathFinder::BuildPointPath FAILED! path sized %d returned\n", pointCount);
        BuildShortcut();
        m_type = PATHFIND_NOPATH;
        return;
    }

    m_pathPoints.resize(pointCount);
    for (uint32 i = 0; i < pointCount; ++i)
        m_pathPoints[i] = Vector3(pathPoints[i * VERTEX_SIZE + 2], pathPoints[i * VERTEX_SIZE], pathPoints[i * VERTEX_SIZE + 1]);

    // first point is always our current location - we need the next one
    setActualEndPosition(m_pathPoints[pointCount - 1]);

    // force the given destination, if needed
    bool forceDestination = (m_forceDestination && (!(m_type & PATHFIND_NORMAL) || !inRange(getEndPosition(), getActualEndPosition(), 1.0f, 1.0f)));
    if (forceDestination)
    {
        // we may want to keep partial subpath
        if (dist3DSqr(getActualEndPosition(), getEndPosition()) <
                0.3f * dist3DSqr(getStartPosition(), getEndPosition()))
        {
            setActualEndPosition(getEndPosition());
            m_pathPoints[m_pathPoints.size() - 1] = getEndPosition();
        }
        else
        {
            setActualEndPosition(getEndPosition());
            BuildShortcut();
        }

        m_type |= PATHFIND_DEST_FORCED;
        if (m_sourceUnit->CanFly())
            m_type |= PATHFIND_FLYPATH;
    }

    //DEBUG_FILTER_LOG(LOG_FILTER_PATHFINDING, "++ PathFinder::BuildPointPath path type %d size %d poly-size %d\n", m_type, pointCount, m_polyLength);
}

// SMOOTH_STALL_FALLBACK_20261014: path along the existing poly corridor,
// built from its corners and resampled on the corridor surface (see below).
// Rejected (caller keeps the old NOPATH result) unless every corridor polygon
// is still valid and passes the filter the corridor was built with, no
// off-mesh connection is involved, every corner lies on a corridor polygon,
// every resampled point lies on a corridor polygon, no polygon boundary has a
// height jump above 2 * walkableClimb and the point limit is not exceeded. Points use the layout and the +0.5 height offset of
// findSmoothPath().
bool PathInfo::BuildStraightPathFallback(const float* startPoint, const float* endPoint, float* pathPoints, uint32& pointCount)
{
    pointCount = 0;
    if (!m_polyLength || !m_navMesh || !m_navMeshQuery)
        return false;

    // Raw tile/polygon pointers are read below; keep the navmesh read scope
    // for the whole function (same pattern as fixupShortcuts()).
    auto navRead = m_navMesh->acquireRead();

    for (uint32 i = 0; i < m_polyLength; ++i)
    {
        const dtMeshTile* tile = nullptr;
        const dtPoly* poly = nullptr;
        if (dtStatusFailed(m_navMesh->getTileAndPolyByRef(m_pathPolyRefs[i], &tile, &poly)))
            return false;
        // Same test as dtQueryFilter::passFilter() (not exported by our Detour build).
        if (poly->getType() != DT_POLYTYPE_GROUND ||
            !(poly->flags & m_filter.getIncludeFlags()) || (poly->flags & m_filter.getExcludeFlags()))
            return false;
        // Consecutive corridor polygons must still be connected.
        if (i + 1 < m_polyLength)
        {
            bool linked = false;
            for (unsigned int l = poly->firstLink; l != DT_NULL_LINK && !linked; l = tile->links[l].next)
                linked = (tile->links[l].ref == m_pathPolyRefs[i + 1]);
            if (!linked)
                return false;
        }
    }

    float corners[MAX_POINT_PATH_LENGTH * VERTEX_SIZE];
    unsigned char cornerFlags[MAX_POINT_PATH_LENGTH];
    dtPolyRef cornerRefs[MAX_POINT_PATH_LENGTH];
    uint32 cornerCount = 0;
    dtStatus const dtResult = m_navMeshQuery->findStraightPath(startPoint, endPoint, m_pathPolyRefs, m_polyLength,
        corners, cornerFlags, cornerRefs, (int*)&cornerCount, MAX_POINT_PATH_LENGTH);
    if (dtStatusFailed(dtResult) || (dtResult & DT_BUFFER_TOO_SMALL) || cornerCount < 2)
        return false;

    for (uint32 i = 0; i < cornerCount; ++i)
    {
        if (cornerFlags[i] & DT_STRAIGHTPATH_OFFMESH_CONNECTION)
            return false;
        // The end corner carries ref 0 by Detour contract; all others must be
        // a corridor polygon.
        if (i + 1 < cornerCount || cornerRefs[i])
        {
            bool inCorridor = false;
            for (uint32 k = 0; k < m_polyLength && !inCorridor; ++k)
                inCorridor = (m_pathPolyRefs[k] == cornerRefs[i]);
            if (!inCorridor)
                return false;
        }
    }

    // Height of a point on the corridor, searching from the polygon the
    // previous point was found on (corridor order follows the route, so an
    // overlapping polygon of another layer later in the corridor is not taken).
    uint32 corridorIndex = 0;
    auto corridorHeight = [&](const float* pos, float& height) -> bool
    {
        for (uint32 k = corridorIndex; k < m_polyLength; ++k)
            if (dtStatusSucceed(m_navMeshQuery->getPolyHeight(m_pathPolyRefs[k], pos, &height)))
            {
                corridorIndex = k;
                return true;
            }
        for (uint32 k = corridorIndex; k-- > 0;)
            if (dtStatusSucceed(m_navMeshQuery->getPolyHeight(m_pathPolyRefs[k], pos, &height)))
            {
                corridorIndex = k;
                return true;
            }
        // A point exactly on a shared edge or vertex: accept the corridor
        // polygon it touches.
        for (uint32 k = corridorIndex; k < m_polyLength; ++k)
        {
            float closest[VERTEX_SIZE];
            if (dtStatusSucceed(m_navMeshQuery->closestPointOnPoly(m_pathPolyRefs[k], pos, closest, nullptr)) &&
                dtVdist2DSqr(closest, pos) < 0.05f * 0.05f)
            {
                height = closest[1];
                corridorIndex = k;
                return true;
            }
        }
        return false;
    };

    // Probe the corridor surface every 0.5 yd and emit a point every 4 yd,
    // at every corner and on both sides of a height change steeper than half
    // the tile's walkableClimb between two probes, so the segments follow the
    // surface instead of cutting through a ledge. Reject the fallback when the
    // height jump across a polygon boundary exceeds 2 * walkableClimb, the
    // vertical tolerance Detour itself uses to connect tile-seam polygons.
    static float const RESAMPLE_STEP = SMOOTH_PATH_STEP_SIZE * 2.0f;
    static float const PROBE_STEP = SMOOTH_PATH_STEP_SIZE * 0.25f;
    uint32 const limit = std::min<uint32>(m_pointPathLimit, MAX_POINT_PATH_LENGTH);
    uint32 n = 0;
    float lastEmitted[VERTEX_SIZE] = { 0.0f, 0.0f, 0.0f };
    float prevPos[VERTEX_SIZE] = { 0.0f, 0.0f, 0.0f };
    float prevHeight = 0.0f;
    float prevClimb = 0.0f;
    dtPolyRef prevRef = 0;
    bool prevEmitted = false;
    auto emitPoint = [&](const float* p, float height) -> bool
    {
        if (n >= limit)
            return false;
        pathPoints[n * VERTEX_SIZE + 0] = p[0];
        pathPoints[n * VERTEX_SIZE + 1] = height + 0.5f;
        pathPoints[n * VERTEX_SIZE + 2] = p[2];
        dtVcopy(lastEmitted, p);
        ++n;
        return true;
    };
    for (uint32 i = 0; i < cornerCount; ++i)
    {
        float const* a = &corners[i * VERTEX_SIZE];
        uint32 steps = 1;
        if (i + 1 < cornerCount)
        {
            float const* b = &corners[(i + 1) * VERTEX_SIZE];
            steps = std::max<uint32>(1, uint32(ceilf(dtVdist2D(a, b) / PROBE_STEP)));
        }
        for (uint32 s = 0; s < steps; ++s)
        {
            if (i + 1 == cornerCount && s > 0)
                break;
            float pos[VERTEX_SIZE];
            if (i + 1 < cornerCount)
                dtVlerp(pos, a, &corners[(i + 1) * VERTEX_SIZE], float(s) / float(steps));
            else
                dtVcopy(pos, a);
            float height = 0.0f;
            if (!corridorHeight(pos, height))
                return false;
            dtPolyRef const ref = m_pathPolyRefs[corridorIndex];
            const dtMeshTile* tile = nullptr;
            const dtPoly* poly = nullptr;
            if (dtStatusFailed(m_navMesh->getTileAndPolyByRef(ref, &tile, &poly)) || !tile->header)
                return false;
            float const climb = tile->header->walkableClimb;

            bool emitNow = (s == 0); // every corner, including the end point
            if (prevRef)
            {
                if (ref != prevRef)
                {
                    // Jump across the boundary, measured on both polygons at
                    // the boundary point so terrain slope between probes does
                    // not count.
                    float edge[VERTEX_SIZE];
                    float other[VERTEX_SIZE];
                    if (dtStatusFailed(m_navMeshQuery->closestPointOnPoly(prevRef, pos, edge, nullptr)) ||
                        dtStatusFailed(m_navMeshQuery->closestPointOnPoly(ref, edge, other, nullptr)) ||
                        fabsf(other[1] - edge[1]) > 2.0f * std::min(climb, prevClimb))
                        return false;
                }
                if (fabsf(height - prevHeight) > 0.5f * std::min(climb, prevClimb))
                {
                    if (!prevEmitted && !emitPoint(prevPos, prevHeight))
                        return false;
                    emitNow = true;
                }
            }
            if (!emitNow && dtVdist2DSqr(pos, lastEmitted) >= RESAMPLE_STEP * RESAMPLE_STEP)
                emitNow = true;
            if (emitNow && !emitPoint(pos, height))
                return false;

            dtVcopy(prevPos, pos);
            prevHeight = height;
            prevClimb = climb;
            prevRef = ref;
            prevEmitted = emitNow;
        }
    }
    if (n < 2)
        return false;

    pointCount = n;
    DETAIL_LOG("PathFinder: smooth path stalled for %s, using corridor fallback path (%u corners, %u points, %u polys)",
        m_sourceUnit ? m_sourceUnit->GetName() : "?", cornerCount, n, m_polyLength);
    return true;
}

void PathInfo::BuildShortcut()
{
    clear();

    // make two point path, our curr pos is the start, and dest is the end
    m_pathPoints.resize(2);

    // set start and a default next position
    m_pathPoints[0] = getStartPosition();
    m_pathPoints[1] = getActualEndPosition();

    m_type = PATHFIND_SHORTCUT;
    if (m_sourceUnit->CanFly())
        m_type |= PATHFIND_FLYPATH | PATHFIND_NORMAL;
}

void PathInfo::BuildUnderwaterPath()
{
    clear();

    // make two point path, our curr pos is the start, and dest is the end
    m_pathPoints.resize(2);

    // set start and a default next position
    m_pathPoints[0] = getStartPosition();
    m_pathPoints[1] = getActualEndPosition();
    GridMapLiquidData liquidData;
    uint32 liquidStatus = m_sourceUnit->GetTerrain()->getLiquidStatus(getActualEndPosition().x, getActualEndPosition().y, getActualEndPosition().z, MAP_ALL_LIQUIDS, &liquidData);
    // No water here ...
    if (liquidStatus == LIQUID_MAP_NO_WATER)
    {
        m_type = PATHFIND_SHORTCUT;
        if (m_sourceUnit->CanWalk())
        {
            // Find real height
            m_type |= PATHFIND_NORMAL;
            m_sourceUnit->UpdateGroundPositionZ(m_pathPoints[1].x, m_pathPoints[1].y, m_pathPoints[1].z);
        }
        else
        {
            m_type |= PATHFIND_INCOMPLETE;
            m_pathPoints[1] = getStartPosition();
        }
        return;
    }
    m_type = PATHFIND_BLANK;
    if (m_pathPoints[1].z > liquidData.level)
    {
        if (!m_sourceUnit->CanFly())
        {
            m_pathPoints[1].z = liquidData.level;
            if (m_pathPoints[1].z > (liquidData.level + 2))
                m_type |= PATHFIND_INCOMPLETE;
        }
    }
    if (!(m_type & PATHFIND_INCOMPLETE))
        m_type |= PATHFIND_NORMAL;
    m_type |= PATHFIND_UNDERWATER;
}

void PathInfo::createFilter()
{
    unsigned short includeFlags = 0x0;
    unsigned short excludeFlags = 0x0;

    m_machineDrivenNoSteep = false;

    if (!m_sourceUnit)
    {
        m_filter.setIncludeFlags(NAV_GROUND | NAV_WATER);
        m_filter.setExcludeFlags(0);
        return;
    }

    if (m_sourceUnit->CanWalk())
        includeFlags |= NAV_GROUND;          // walk

    if (m_sourceUnit->CanSwim())
    {
        if (m_sourceUnit->GetTypeId() == TYPEID_PLAYER)
            includeFlags |= NAV_WATER;
        else // creatures don't take environmental damage
            includeFlags |= (NAV_WATER | NAV_MAGMA | NAV_SLIME);
    }

    m_filter.setIncludeFlags(includeFlags);
    m_filter.setExcludeFlags(excludeFlags);

    // BOT_STEEP_SLOPES_C1_20261002: the mmap generator marks terrain between
    // the player climb limit (52 deg) and the hard limit as NAV_STEEP_SLOPES
    // and leaves it walkable for creatures. A client cannot walk up it; a
    // machine-driven player moves by server spline and could, which let bots
    // cross mountain ranges. The decision is taken once per PathInfo; the flag
    // is applied per request in calculate() (see noSteepSlopes()).
    // Players with a client, creatures, instances, battlegrounds and
    // transports keep the filter built above.
    if (IsMachineDrivenNoSteepSlopes() && m_sourceUnit->IsPlayer() && !m_sourceUnit->GetTransport())
    {
        Map const* map = m_sourceUnit->FindMap();
        if (map && !map->Instanceable() &&
            Script_IsMachineDriven(static_cast<Player const*>(m_sourceUnit)))
            m_machineDrivenNoSteep = true;
    }

    updateFilter();
}

void PathInfo::updateFilter()
{
}


void PathInfo::FillTargetAllowedFlags(Unit* target)
{
    m_targetAllowedFlags = 0;
    if (target->CanSwim())
        m_targetAllowedFlags |= NAV_WATER | NAV_SLIME | NAV_MAGMA;
    if (target->CanWalk())
        m_targetAllowedFlags |= NAV_GROUND;
    if (!target->IsPlayer())
        m_targetAllowedFlags |= NAV_STEEP_SLOPES;
}

bool PathInfo::HaveTiles(const Vector3& p) const
{
    if (m_transport)
        return true;
    int tx, ty;
    float point[VERTEX_SIZE] = {p.y, p.z, p.x};

    // check if the start and end point have a .mmtile loaded
    m_navMesh->calcTileLoc(point, &tx, &ty);
    return (m_navMesh->getTileAt(tx, ty, 0) != nullptr);
}

uint32 PathInfo::fixupCorridor(dtPolyRef* path, const uint32 npath, const uint32 maxPath,
                               const dtPolyRef* visited, const uint32 nvisited)
{
    int32 furthestPath = -1;
    int32 furthestVisited = -1;

    // Find furthest common polygon.
    for (int32 i = npath - 1; i >= 0; --i)
    {
        bool found = false;
        for (int32 j = nvisited - 1; j >= 0; --j)
        {
            if (path[i] == visited[j])
            {
                furthestPath = i;
                furthestVisited = j;
                found = true;
            }
        }
        if (found)
            break;
    }

    // If no intersection found just return current path.
    if (furthestPath == -1 || furthestVisited == -1)
        return npath;

    // Concatenate paths.

    // Adjust beginning of the buffer to include the visited.
    uint32 req = nvisited - furthestVisited;
    uint32 orig = uint32(furthestPath + 1) < npath ? furthestPath + 1 : npath;
    uint32 size = npath > orig ? npath - orig : 0;
    if (req + size > maxPath)
        size = maxPath - req;

    if (size)
        memmove(path + req, path + orig, size * sizeof(dtPolyRef));

    // Store visited
    for (uint32 i = 0; i < req; ++i)
        path[i] = visited[(nvisited - 1) - i];

    return req + size;
}

int fixupShortcuts(dtPolyRef* path, int npath, dtNavMeshQuery const* navQuery)
{
    auto navRead = navQuery->getAttachedNavMesh()->acquireRead();
    if (npath < 3)
        return npath;

    // Get connected polygons
    static const int maxNeis = 16;
    dtPolyRef neis[maxNeis];
    int nneis = 0;

    const dtMeshTile* tile = 0;
    const dtPoly* poly = 0;
    if (dtStatusFailed(navQuery->getAttachedNavMesh()->getTileAndPolyByRef(path[0], &tile, &poly)))
        return npath;

    for (unsigned int k = poly->firstLink; k != DT_NULL_LINK; k = tile->links[k].next)
    {
        const dtLink* link = &tile->links[k];
        if (link->ref != 0)
        {
            if (nneis < maxNeis)
                neis[nneis++] = link->ref;
        }
    }

    // If any of the neighbour polygons is within the next few polygons
    // in the path, short cut to that polygon directly.
    static const int maxLookAhead = 6;
    int cut = 0;
    for (int i = dtMin(maxLookAhead, npath) - 1; i > 1 && cut == 0; i--)
    {
        for (int j = 0; j < nneis; j++)
        {
            if (path[i] == neis[j])
            {
                cut = i;
                break;
            }
        }
    }
    if (cut > 1)
    {
        int offset = cut - 1;
        npath -= offset;
        for (int i = 1; i < npath; i++)
            path[i] = path[i + offset];
    }

    return npath;
}

bool PathInfo::getSteerTarget(const float* startPos, const float* endPos, const float minTargetDist, const dtPolyRef* path, const uint32 pathSize, float* steerPos, unsigned char& steerPosFlag, dtPolyRef& steerPosRef) const
{
    // Find steer target.
    static const uint32 MAX_STEER_POINTS = 3;
    float steerPath[MAX_STEER_POINTS * VERTEX_SIZE];
    unsigned char steerPathFlags[MAX_STEER_POINTS];
    dtPolyRef steerPathPolys[MAX_STEER_POINTS];
    uint32 nsteerPath = 0;
    dtStatus dtResult = m_navMeshQuery->findStraightPath(startPos, endPos, path, pathSize,
                        steerPath, steerPathFlags, steerPathPolys, (int*)&nsteerPath, MAX_STEER_POINTS);
    if (!nsteerPath || dtStatusFailed(dtResult))
        return false;

    // Find vertex far enough to steer to.
    uint32 ns = 0;
    while (ns < nsteerPath)
    {
        // Stop at Off-Mesh link or when point is further than slop away.
        if ((steerPathFlags[ns] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) ||
                !inRangeYZX(&steerPath[ns * VERTEX_SIZE], startPos, minTargetDist, 1000.0f))
            break;
        ns++;
    }
    // Failed to find good point to steer to.
    if (ns >= nsteerPath)
        return false;

    dtVcopy(steerPos, &steerPath[ns * VERTEX_SIZE]);
    steerPos[1] = startPos[1];  // keep Z value
    steerPosFlag = steerPathFlags[ns];
    steerPosRef = steerPathPolys[ns];

    return true;
}

//Compute the cross product AB x AC
float CrossProduct(float* pointA, float* pointB, float* pointC)
{
    float AB[2];
    float AC[2];
    AB[0] = pointB[0] - pointA[0];
    AB[1] = pointB[1] - pointA[1];
    AC[0] = pointC[0] - pointA[0];
    AC[1] = pointC[1] - pointA[1];
    float cross = AB[0] * AC[1] - AB[1] * AC[0];

    return cross;
}

//Compute the distance from A to B
float Distance(float* pointA, float* pointB)
{
    float d1 = pointA[0] - pointB[0];
    float d2 = pointA[2] - pointB[2];

    return sqrt(d1 * d1 + d2 * d2);
}

float Distance2DPointToLineYZX(float* lineA, float* lineB, float* point)
{
    return std::abs(CrossProduct(lineA, lineB, point) / Distance(lineA, lineB));
}

dtStatus PathInfo::findSmoothPath(const float* startPos, const float* endPos,
                                  const dtPolyRef* polyPath, uint32 polyPathSize,
                                  float* smoothPath, int* smoothPathSize, uint32 maxSmoothPathSize)
{
    bool simplifyPath = false;
    *smoothPathSize = 0;
    m_smoothPathStalled = false;   // SMOOTH_STALL_FALLBACK_20261014: also on the early failure returns below
    uint32 nsmoothPath = 0;

    dtPolyRef polys[MAX_PATH_LENGTH];
    memcpy(polys, polyPath, sizeof(dtPolyRef)*polyPathSize);
    uint32 npolys = polyPathSize;

    float iterPos[VERTEX_SIZE], targetPos[VERTEX_SIZE];
    int32 nSkippedPoints = 0;
    if (dtStatusFailed(m_navMeshQuery->closestPointOnPolyBoundary(polys[0], startPos, iterPos)))
        return DT_FAILURE;

    if (dtStatusFailed(m_navMeshQuery->closestPointOnPolyBoundary(polys[npolys - 1], endPos, targetPos)))
        return DT_FAILURE;

    dtVcopy(&smoothPath[nsmoothPath * VERTEX_SIZE], iterPos);
    nsmoothPath++;

    // SMOOTH_STALL_FALLBACK_20261014: observe only; the loop below is unchanged.
    // Stagnation = 8 consecutive steps with < 0.05 yd horizontal progress.
    // Oscillation = 2 returns to a position (within 0.05 yd, same poly) seen
    // during the previous 8 steps.
    static const uint32 STALL_HISTORY = 8;
    float stallPos[STALL_HISTORY][VERTEX_SIZE];
    dtPolyRef stallRef[STALL_HISTORY];
    uint32 stallHistory = 0;
    uint32 slowSteps = 0;
    uint32 repeats = 0;

    // Move towards target a small advancement at a time until target reached or
    // when ran out of memory to store the path.
    while (npolys && nsmoothPath < maxSmoothPathSize)
    {
        // Find location to steer towards.
        float steerPos[VERTEX_SIZE];
        unsigned char steerPosFlag;
        dtPolyRef steerPosRef = INVALID_POLYREF;

        if (!getSteerTarget(iterPos, targetPos, SMOOTH_PATH_SLOP, polys, npolys, steerPos, steerPosFlag, steerPosRef))
            break;

        bool const endOfPath = (steerPosFlag & DT_STRAIGHTPATH_END) != 0;
        bool const offMeshConnection = (steerPosFlag & DT_STRAIGHTPATH_OFFMESH_CONNECTION) != 0;

        // Find movement delta.
        float delta[VERTEX_SIZE];
        dtVsub(delta, steerPos, iterPos);
        float len = sqrtf(dtVdot(delta, delta));
        // If the steer target is end of path or off-mesh link, do not move past the location.
        if ((endOfPath || offMeshConnection) && len < SMOOTH_PATH_STEP_SIZE)
            len = 1.0f;
        else if (len < SMOOTH_PATH_STEP_SIZE*4)
            len = SMOOTH_PATH_STEP_SIZE / len;
        else
            len = SMOOTH_PATH_STEP_SIZE*4 / len;

        float moveTgt[VERTEX_SIZE];
        dtVmad(moveTgt, iterPos, delta, len);

        // Move
        float result[VERTEX_SIZE];
        const static uint32 MAX_VISIT_POLY = 16;
        dtPolyRef visited[MAX_VISIT_POLY];

        uint32 nvisited = 0;

        if (dtStatusFailed(m_navMeshQuery->moveAlongSurface(polys[0], iterPos, moveTgt, &m_filter, result, visited, (int*)&nvisited, MAX_VISIT_POLY)))
            return DT_FAILURE;

        npolys = fixupCorridor(polys, npolys, MAX_PATH_LENGTH, visited, nvisited);
        npolys = fixupShortcuts(polys, npolys, m_navMeshQuery);

        if (dtStatusFailed(m_navMeshQuery->getPolyHeight(polys[0], result, &result[1])))
            DEBUG_LOG("Cannot find height at position X: %f Y: %f Z: %f for %s", result[2], result[0], result[1], m_sourceUnit->GetName());

        result[1] += 0.5f;

        if (!m_smoothPathStalled)
        {
            float const dx = result[0] - iterPos[0];
            float const dz = result[2] - iterPos[2];
            slowSteps = (dx * dx + dz * dz < 0.05f * 0.05f) ? slowSteps + 1 : 0;
            for (uint32 h = 0; h < stallHistory && h < STALL_HISTORY; ++h)
            {
                float const hx = result[0] - stallPos[h][0];
                float const hz = result[2] - stallPos[h][2];
                if (stallRef[h] == polys[0] && hx * hx + hz * hz < 0.05f * 0.05f)
                {
                    ++repeats;
                    break;
                }
            }
            dtVcopy(stallPos[stallHistory % STALL_HISTORY], result);
            stallRef[stallHistory % STALL_HISTORY] = polys[0];
            ++stallHistory;
            if (slowSteps >= 8 || repeats >= 2)
                m_smoothPathStalled = true;
        }

        dtVcopy(iterPos, result);

        // Handle end of path and off-mesh links when close enough.
        if (endOfPath && inRangeYZX(iterPos, steerPos, SMOOTH_PATH_SLOP, 1.0f))
        {
            // Reached end of path.
            if (dtStatusSucceed(m_navMeshQuery->getPolyHeight(polys[0], targetPos, &targetPos[1])))
            {
                targetPos[1] += 0.5f;
                dtVcopy(iterPos, targetPos);
            }
            if (nsmoothPath < maxSmoothPathSize)
            {
                if (nSkippedPoints)
                    dtVcopy(&smoothPath[(nsmoothPath - 1) * VERTEX_SIZE], &smoothPath[nsmoothPath * VERTEX_SIZE]);
                dtVcopy(&smoothPath[nsmoothPath * VERTEX_SIZE], iterPos);
                nsmoothPath++;
            }
            break;
        }
        else if (offMeshConnection && inRangeYZX(iterPos, steerPos, SMOOTH_PATH_SLOP, 1.0f))
        {
            // Advance the path up to and over the off-mesh connection.
            dtPolyRef prevRef = INVALID_POLYREF;
            dtPolyRef polyRef = polys[0];
            uint32 npos = 0;
            while (npos < npolys && polyRef != steerPosRef)
            {
                prevRef = polyRef;
                polyRef = polys[npos];
                npos++;
            }

            for (uint32 i = npos; i < npolys; ++i)
                polys[i - npos] = polys[i];

            npolys -= npos;

            // Handle the connection.
            float startPos[VERTEX_SIZE], endPos[VERTEX_SIZE];
            if (dtStatusSucceed(m_navMesh->getOffMeshConnectionPolyEndPoints(prevRef, polyRef, startPos, endPos)))
            {
                if (nsmoothPath < maxSmoothPathSize)
                {
                    dtVcopy(&smoothPath[nsmoothPath * VERTEX_SIZE], startPos);
                    nsmoothPath++;
                }
                // Move position at the other side of the off-mesh link.
                dtVcopy(iterPos, endPos);

                if (dtStatusFailed(m_navMeshQuery->getPolyHeight(polys[0], iterPos, &iterPos[1])))
                    return DT_FAILURE;

                iterPos[1] += 0.2f;
            }
        }

        // Store results.
        if (nsmoothPath < maxSmoothPathSize)
        {
            // Nostalrius: do we need to store this point ? Don't use 10 points to make a straight line: 2 are enough !
            // We eventually remove the last one
            if (simplifyPath && nsmoothPath >= 2 && nSkippedPoints >= 0)
            {
                // Check z-delta. Needed ... ?
                /*
                float currentZ = iterPos[1];
                float lastZ = smoothPath[(nsmoothPath - 1)* VERTEX_SIZE + 1];
                float lastLastZ = smoothPath[(nsmoothPath - 2)* VERTEX_SIZE + 1];*/
                if (nSkippedPoints < 20 &&  // Prevent infinite loop here
                        Distance2DPointToLineYZX(&smoothPath[(nsmoothPath - 2)* VERTEX_SIZE], &smoothPath[(nsmoothPath - 1)* VERTEX_SIZE], iterPos) < 0.8f) // Replace the last point.
                {
                    dtVcopy(&smoothPath[nsmoothPath * VERTEX_SIZE], iterPos);
                    ++nSkippedPoints;
                    continue;
                }
                else if (nSkippedPoints)
                    dtVcopy(&smoothPath[(nsmoothPath - 1) * VERTEX_SIZE], &smoothPath[nsmoothPath * VERTEX_SIZE]);
            }
            nSkippedPoints = 0;
            dtVcopy(&smoothPath[nsmoothPath * VERTEX_SIZE], iterPos);
            nsmoothPath++;
        }
    }

    *smoothPathSize = nsmoothPath;

    // this is most likely a loop
    return nsmoothPath < MAX_POINT_PATH_LENGTH ? DT_SUCCESS : DT_FAILURE;
}

// Nostalrius
bool PathInfo::UpdateForCaster(Unit* pTarget, float castRange)
{
    // If already in range and LOS
    if (pTarget->IsWithinDist3d(m_sourceUnit->GetPositionX(), m_sourceUnit->GetPositionY(), m_sourceUnit->GetPositionZ(), castRange) &&
            pTarget->IsWithinLOS(m_sourceUnit->GetPositionX(), m_sourceUnit->GetPositionY(), m_sourceUnit->GetPositionZ()))
    {
        clear();
        m_type = PathType(PATHFIND_SHORTCUT | PATHFIND_NORMAL | PATHFIND_CASTER);
        m_pathPoints.resize(2);
        m_pathPoints[0] = getStartPosition();
        m_pathPoints[1] = getStartPosition();
        return true;
    }
    uint32 maxIndex = m_pathPoints.size() - 1;
    // We have always keep at least 2 points (else, there is no mvt !)
    for (uint32 i = 1; i <= maxIndex; ++i)
    {
        if (pTarget->IsWithinDist3d(m_pathPoints[i].x, m_pathPoints[i].y, m_pathPoints[i].z, castRange) &&
                pTarget->IsWithinLOS(m_pathPoints[i].x, m_pathPoints[i].y, m_pathPoints[i].z))
        {
            Vector3 startPoint = m_pathPoints[i - 1];
            Vector3 endPoint = m_pathPoints[i];
            Vector3 dirVect = endPoint - startPoint;
            float targetDist1 = pTarget->GetDistance(m_pathPoints[i].x, m_pathPoints[i].y, m_pathPoints[i].z);
            float targetDist2 = pTarget->GetDistance(m_pathPoints[i - 1].x, m_pathPoints[i - 1].y, m_pathPoints[i - 1].z);
            if ((targetDist2 > targetDist1) && (targetDist2 > castRange))
            {
                float nonInRangeDist = (targetDist2 - castRange / targetDist2 - targetDist1);
                float directionLength = sqrt(dirVect.squaredLength());
                // Thales not applicable but still a valid start point due to conditions.
                startPoint += dirVect * nonInRangeDist / directionLength;
            }

            if (pTarget->IsWithinDist3d(startPoint.x, startPoint.y, startPoint.z, castRange) &&
                    pTarget->IsWithinLOS(startPoint.x, startPoint.y, startPoint.z))
                m_pathPoints[i] = startPoint;
            m_pathPoints.resize(i + 1);

            return false;
        }
    }
    return false;
}


bool PathInfo::UpdateForMelee(Unit* pTarget, float meleeReach)
{
    // Si deja en ligne de vision, et a distance, c'est bon.
    if (pTarget->IsWithinDist3d(m_sourceUnit->GetPositionX(), m_sourceUnit->GetPositionY(), m_sourceUnit->GetPositionZ(), meleeReach))
    {
        clear();
        m_type = PathType(PATHFIND_SHORTCUT | PATHFIND_NORMAL | PATHFIND_CASTER);
        m_pathPoints.resize(2);
        m_pathPoints[0] = getStartPosition();
        m_pathPoints[1] = getStartPosition();
        return true;
    }

    uint32 maxIndex = m_pathPoints.size() - 1;
    // We have always keep at least 2 points (else, there is no mvt !)
    for (uint32 i = 1; i <= maxIndex; ++i)
    {
        if (pTarget->IsWithinDist3d(m_pathPoints[i].x, m_pathPoints[i].y, m_pathPoints[i].z, meleeReach))
        {
            Vector3 dirVect;
            pTarget->GetPosition(dirVect.x, dirVect.y, dirVect.z);
            dirVect -= m_pathPoints[i - 1];
            float targetDist = pTarget->GetDistance(m_pathPoints[i - 1].x, m_pathPoints[i - 1].y, m_pathPoints[i - 1].z) - meleeReach;
            float directionLength = sqrt(dirVect.squaredLength());
            m_pathPoints[i] = m_pathPoints[i - 1] + dirVect * targetDist / directionLength;
            m_pathPoints.resize(i + 1);
            return false;
        }
    }
    return false;
}


void PathInfo::CutPathWithDynamicLoS()
{
    uint32 maxIndex = m_pathPoints.size() - 1;
    Vector3 out;
    // We have always keep at least 2 points (else, there is no mvt !)
    for (uint32 i = 1; i <= maxIndex; ++i)
        if (m_sourceUnit->GetMap()->GetDynamicObjectHitPos(m_pathPoints[i - 1], m_pathPoints[i], out, -0.1f))
        {
            m_pathPoints[i] = out;
            m_pathPoints.resize(i + 1);
            break;
        }
}

float PathInfo::Length() const
{
    ASSERT(m_pathPoints.size());
    float length = 0.0f;
    uint32 maxIndex = m_pathPoints.size() - 1;
    for (uint32 i = 1; i <= maxIndex; ++i)
        length += (m_pathPoints[i - 1] - m_pathPoints[i]).length();
    return length;
}

bool PathInfo::inRangeYZX(const float* v1, const float* v2, float r, float h)
{
    const float dx = v2[0] - v1[0];
    const float dy = v2[1] - v1[1]; // elevation
    const float dz = v2[2] - v1[2];
    return (dx * dx + dz * dz) < r * r && fabsf(dy) < h;
}

bool PathInfo::inRange(const Vector3 &p1, const Vector3 &p2, float r, float h)
{
    Vector3 d = p1 - p2;
    return (d.x * d.x + d.y * d.y) < r * r && fabsf(d.z) < h;
}

float PathInfo::dist3DSqr(const Vector3 &p1, const Vector3 &p2)
{
    return (p1 - p2).squaredLength();
}
