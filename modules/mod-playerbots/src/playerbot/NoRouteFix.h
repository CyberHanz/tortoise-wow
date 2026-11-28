#pragma once

// NO_ROUTE_FIX_20261027: pure policy for TravelNodeMap::getFullPath.
//
// Proven cause (t14u): an organic TESTBOT that stands more than 3 yd under, or
// more than 10 yd over, the navmesh gets no start polygon from the core
// (PathInfo::FindWalkPoly, extents 5/10/5 and "not more than 3 yd above").
// BuildPolyPath then returns NOPATH, WorldPosition::getPathStepFrom returns {}
// and getPathFromPath stops at the start point: beginPath = { startPos }.
// The node route needs the same start (getRoute: startPos.getPathTo(node)),
// so it fails too and getFullPath logs NO_ROUTE with walk_remaining == dist.
//
// Fix: for bots, and only when the navmesh path made no step
// at all, the existing WorldPosition::ClosestCorrectPoint finds the nearest
// ground polygon in a bounded column. The route is then computed from there,
// the path is { bot, mesh point, ... }: the bot walks/drops onto the mesh,
// no teleport. One findNearestPoly + the pathfinding getFullPath does anyway.
// NO_ROUTE_SAFETY_20261027: only when that straight leg is safe (see below).

#include <cmath>
#include <cstddef>
#include <cstdio> // NO_ROUTE_SAFETY_20261027: FormatSnapOutcome

namespace no_route_fix
{
    // Horizontal half extent: the same 5 yd the core FindWalkPoly searches.
    constexpr float kSnapRange = 5.0f;
    // Vertical half extent: the largest single Z step MoveTo2 still accepts
    // (its abnormal-climb guard rejects maxZDelta > 50). Not area specific.
    // NO_ROUTE_SAFETY_20261027: the column stays 50 so start_snap= shows the
    // real offset; kMaxSnapUp/kMaxSnapFall below decide what may be used.
    constexpr float kSnapHeight = 50.0f;
    // A snap that moves less than this is the same point: nothing gained.
    constexpr float kMinSnapMove = 0.5f;

    struct StartState
    {
        bool organic = false;      // eligible bot session
        bool sameMap = false;      // start and end on one map
        std::size_t beginPathSize = 0; // getPathFromPath({ start }) result size
        bool onTransport = false;  // passenger offsets: never snap
        bool taxiFlight = false;   // on a flight path: never snap
        bool inWater = false;      // swim paths have their own logic
    };

    // The navmesh path from the start made no step (only the start point).
    inline bool NoNavmeshStep(std::size_t beginPathSize) { return beginPathSize < 2; }

    // Whether getFullPath may look for a mesh point under/over the bot.
    inline bool ShouldTrySnap(StartState const& s)
    {
        return s.organic && s.sameMap && NoNavmeshStep(s.beginPathSize) &&
            !s.onTransport && !s.taxiFlight && !s.inWater;
    }

    // The point ClosestCorrectPoint returned is inside the searched column and
    // is really somewhere else than the bot.
    inline bool AcceptSnap(float dx, float dy, float dz)
    {
        float const d2 = std::sqrt(dx * dx + dy * dy);
        float const d3 = std::sqrt(dx * dx + dy * dy + dz * dz);
        return d2 <= kSnapRange * 1.4143f && std::fabs(dz) <= kSnapHeight && d3 >= kMinSnapMove;
    }

    // getPathFromPath({ start, snapped }) keeps both points; only a path with
    // at least one navmesh step after the snapped point is an improvement.
    inline bool SnapPathUsable(std::size_t snapPathSize) { return snapPathSize > 2; }

    // NO_ROUTE_SAFETY_20261027 (t15u): the bot -> mesh point leg is not
    // pathfound. DispatchMovement (MovementActions.cpp) puts the live bot
    // position in front of the path and MotionMaster::MovePath launches one
    // spline through all points, so this leg is a straight line with no
    // collision. A valid mesh point alone is therefore not enough:
    //  - up: at most the navmesh walkable climb (mmtile header walkableClimb
    //    1.8 yd); anything higher is a climb through a floor/ceiling;
    //  - down: at most the height the core still treats as a harmless drop
    //    (Player::HandleFall: no damage below 14.57 yd);
    //  - and the straight leg must have line of sight (vmap + dynamic objects,
    //    one ray, only after the route had already failed).
    // A rejected snap keeps the old behaviour (M1 / NO_ROUTE).
    constexpr float kMaxSnapUp = 1.8f;
    constexpr float kMaxSnapFall = 14.5f;

    enum class SnapOutcome
    {
        None,       // not tried (gating false or the path made a step)
        Fail,       // no mesh point / no usable path from it
        RejectUp,   // mesh point too far above the bot
        RejectFall, // mesh point too far below the bot
        RejectLos,  // straight leg bot -> mesh point blocked by geometry
        Ok          // snap used
    };

    // Height rule only (no LOS): Ok, RejectUp or RejectFall.
    inline SnapOutcome ClassifySnapHeight(float dz)
    {
        if (!std::isfinite(dz))
            return SnapOutcome::Fail;
        if (dz > kMaxSnapUp)
            return SnapOutcome::RejectUp;
        if (dz < -kMaxSnapFall)
            return SnapOutcome::RejectFall;
        return SnapOutcome::Ok;
    }

    // Whole decision once the mesh point passed AcceptSnap. losClear is only
    // consulted (and in getFullPath only computed) when the height rule passed.
    inline SnapOutcome DecideSnap(float dz, bool losClear, bool pathUsable)
    {
        SnapOutcome const height = ClassifySnapHeight(dz);
        if (height != SnapOutcome::Ok)
            return height;
        if (!losClear)
            return SnapOutcome::RejectLos;
        return pathUsable ? SnapOutcome::Ok : SnapOutcome::Fail;
    }

    // NO_ROUTE_DIAG_20261027 text for start_snap=: none, fail, reject_up_<dz>,
    // reject_fall_<dz>, reject_los, ok_<dz>.
    inline void FormatSnapOutcome(char* buf, std::size_t size, SnapOutcome o, float dz)
    {
        if (!buf || !size)
            return;
        switch (o)
        {
            case SnapOutcome::None:       std::snprintf(buf, size, "none"); break;
            case SnapOutcome::Fail:       std::snprintf(buf, size, "fail"); break;
            case SnapOutcome::RejectUp:   std::snprintf(buf, size, "reject_up_%+.1f", dz); break;
            case SnapOutcome::RejectFall: std::snprintf(buf, size, "reject_fall_%+.1f", dz); break;
            case SnapOutcome::RejectLos:  std::snprintf(buf, size, "reject_los"); break;
            case SnapOutcome::Ok:         std::snprintf(buf, size, "ok_%+.1f", dz); break;
        }
    }
}
