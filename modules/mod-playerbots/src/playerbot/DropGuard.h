#pragma once

// DROP_GUARD_20261028: pure policy for MovementAction::DispatchMovement.
//
// Proven cause (t16c, Ironforge): a bot is a server-driven player. Its spline
// has no gravity and no collision; it goes in straight legs from point to point.
// Before MovePath launches, every point goes through WorldObject::
// UpdateAllowedPositionZ (core Object.cpp:1978, player branch):
// TerrainInfo::GetWaterOrGroundLevel -> GetHeightStatic, which searches DOWN
// from z + 2 yd, falls back to an unlimited downward search, and for a point
// above or in liquid returns the liquid level (- 2 yd for a swimmer). A point
// the navmesh did not produce (a corpse, a unit, a stored position, a flee or
// revive spot, a raw end point) that lies over an opening or under a solid
// floor is therefore moved to the FIRST surface below it, however far down.
// In Ironforge that is the magma basin of WMO groups 62/64 (floor 501.7,
// basin floor 415.9, magma surface 421.2 -> 419.2): the bot glides in one
// straight leg 60-85 yd down through the floor, and its in-flight positions
// (z 420..500 at the same x/y) are what the NO_ROUTE lines and the saved
// characters show. No navmesh polygon is ever snapped that far (offline
// replay: none of 44,622 Ironforge ground-polygon samples resolves into
// the basin), and stored walk
// paths contain 11 legs out of 398,491 that drop more than 14.5 yd.
//
// Rule for bot ground movement: a launched leg may not
// go further down than the height the core still treats as a harmless drop
// (Player::HandleFall: no damage below 14.57 yd; the same 14.5 as
// NO_ROUTE_SAFETY_20261027), and the height resolution may not lower a point
// by more than that. Landing in water or ocean is exempt (a real player may
// dive); magma and slime are not. A rejected dispatch is a failed move: no
// spline, MoveTo2 records the path failure, the caller picks something else.
// No teleport, no relocation, no new pathfinding.
//
// LAVA_RING_FIX_20261028 (LavaRingFix.h) narrows the cause for Ironforge: the
// lowered points were mostly ordinary floor/grate points that the core's
// GetWaterOrGroundLevel resolved to the magma 80 yd below (liquid of the same
// WMO group counted as "under" the point). ResolveWalkZ now resolves those
// to the floor for bots; this rule also covers real openings.

#include <cmath>
#include <cstddef>

#include "NoRouteFix.h"

namespace drop_guard
{
    // Same limit as the NO_ROUTE start snap (NoRouteFix.h kMaxSnapFall).
    constexpr float kMaxDrop = no_route_fix::kMaxSnapFall;

    struct Gate
    {
        bool organic = false;     // IsOrganicCreateBotAccount
        bool onTransport = false; // passenger offsets: never judged
        bool taxiFlight = false;  // flight path spline: never judged
        bool flying = false;      // flying descends legitimately
        bool swimming = false;    // already in water: depth is not a fall
    };

    inline bool Applies(Gate const& g)
    {
        return g.organic && !g.onTransport && !g.taxiFlight && !g.flying && !g.swimming;
    }

    enum class Verdict
    {
        Ok,
        SnapDrop,    // UpdateAllowedPositionZ lowered a point by more than kMaxDrop
        SegmentDrop, // one straight leg goes down by more than kMaxDrop
        Invalid      // non-finite height
    };

    struct Result
    {
        Verdict verdict = Verdict::Ok;
        std::size_t index = 0; // point that broke the rule (1..n-1)
        float drop = 0.0f;     // yards it went down
    };

    // plannedZ[i]: height of point i as planned; resolvedZ[i]: the height the
    // spline will use (after UpdateAllowedPositionZ; equal for a raw point).
    // Point 0 is replaced by the live position at launch, so the first leg
    // starts at startZ. safeWater(i) is only asked for a point that already
    // broke the rule: true when it lies in water/ocean (not magma/slime).
    template <class SafeWater>
    inline Result Check(float startZ, float const* plannedZ, float const* resolvedZ, std::size_t n, SafeWater safeWater)
    {
        Result r;
        if (!std::isfinite(startZ))
        {
            r.verdict = Verdict::Invalid;
            return r;
        }

        float prev = startZ;
        for (std::size_t i = 1; i < n; ++i)
        {
            float const planned = plannedZ[i];
            float const resolved = resolvedZ[i];
            if (!std::isfinite(planned) || !std::isfinite(resolved))
            {
                r.verdict = Verdict::Invalid;
                r.index = i;
                return r;
            }

            float const snapDrop = planned - resolved; // > 0: the point was lowered
            float const legDrop = prev - resolved;     // > 0: the leg goes down
            if ((snapDrop > kMaxDrop || legDrop > kMaxDrop) && !safeWater(i))
            {
                r.verdict = snapDrop > kMaxDrop ? Verdict::SnapDrop : Verdict::SegmentDrop;
                r.index = i;
                r.drop = snapDrop > kMaxDrop ? snapDrop : legDrop;
                return r;
            }
            prev = resolved;
        }
        return r;
    }

    // One straight leg (a point dispatch without pathfinding).
    template <class SafeWater>
    inline Result CheckLeg(float startZ, float endZ, SafeWater safeWater)
    {
        float const z[2] = { startZ, endZ };
        return Check(startZ, z, z, 2, [&](std::size_t) { return safeWater(); });
    }

    // RAW_RISE_GUARD_20261123: the counterpart for a straight leg that goes UP.
    // A point dispatch without pathfinding (MoveSplineInit::MoveTo, no
    // gravity, no collision) carries a bot onto anything at the end point:
    // Barrens 2026-11-23, bots on Orckennel.wmo ledges and roof 3.0-4.5 yd
    // above the ground, separate navmesh islands that no navmesh path
    // reaches (offline Detour: every path from the ground ends INCOMPLETE on
    // the ground below). A raw leg may rise at most what a walking player
    // steps up without a path (the mmaps' walkableClimb, 1.8 yd). A higher end
    // point is accepted only when a complete navmesh walk reaches it (stairs,
    // ramps, slopes keep working); otherwise the dispatch is a failed move,
    // like a refused drop. Jumps (MoveJump), transports, taxis, flying and
    // swimming never come here or are excluded by Applies().
    constexpr float kMaxRawRise = 1.8f;
    constexpr float kRawRiseReachXY = 2.0f; // the walk proof must end this close (2D) ...
    constexpr float kRawRiseReachZ = 1.8f;  // ... and this close in height

    // True when the leg needs the walk proof. A non-finite height is not judged
    // here: Check()/CheckLeg() already refuse it as Invalid.
    inline bool RawLegNeedsWalkProof(float startZ, float endZ)
    {
        return std::isfinite(startZ) && std::isfinite(endZ) && endZ - startZ > kMaxRawRise;
    }

    inline char const* VerdictName(Verdict v)
    {
        switch (v)
        {
            case Verdict::Ok:          return "ok";
            case Verdict::SnapDrop:    return "snap_drop";
            case Verdict::SegmentDrop: return "segment_drop";
            case Verdict::Invalid:     return "invalid";
        }
        return "?";
    }
}
