#ifndef MANGOS_SWIM_TERRAIN_GUARD_H
#define MANGOS_SWIM_TERRAIN_GUARD_H

// SWIM_TERRAIN_GUARD_20261026
// Pure rule: does a straight swim segment run under the ADT heightmap?
//
// A swim segment (PathInfo::BuildUnderwaterPath, the swimmable shortcut of a
// mesh hole, and the module's short underwater/water-to-land steps) is a
// straight line. Its only collision test is Map::FindCollisionModel, which
// asks the vmap tree; the vmap tree holds WMO/M2 model spawns only
// (TileAssembler), never the ADT terrain. A line between two valid water
// points can therefore cross a sandbank or the shelf below the sea surface,
// and a bot whose spline is cut there stays under the seabed.
//
// The tolerance is the core's own water definition: GridMap::getLiquidStatus
// treats a point more than 2 yd below the heightmap as "no water". The last
// kEndSkip yards at both ends are not judged: those are the unit's own
// position and the target's volume (a spawn may sit a little below the floor,
// see WorldPosition::extendPathUnderWater).
//
// The segment sampler uses a height function (x, y, z) -> effective floor.
// Vertical escape uses raw terrain at its endpoints.

#include <cmath>

namespace SwimTerrainGuard
{
    constexpr float kStep = 2.0f;            // yards between samples
    constexpr float kTolerance = 2.0f;       // GridMap::getLiquidStatus: z < ground - 2 is not water
    constexpr float kEndSkip = 3.0f;         // yards not judged at each end
    constexpr int kMaxSamples = 256;         // bounded cost for very long segments
    constexpr float kInvalidHeight = -100000.0f; // INVALID_HEIGHT

    struct Result
    {
        bool cuts = false;
        float worstDepth = 0.0f;             // ground - z at the worst sample (> 0 means below ground)
        float x = 0.0f, y = 0.0f, z = 0.0f;  // worst sample
        int samples = 0;
    };

    template <class HeightFn>
    inline Result Check(float ax, float ay, float az, float bx, float by, float bz, HeightFn height, bool stopOnCut = false)
    {
        Result r;
        float const dx = bx - ax, dy = by - ay, dz = bz - az;
        float const len = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (!std::isfinite(len) || len <= 2.0f * kEndSkip)
            return r;

        float const span = len - 2.0f * kEndSkip;
        int n = int(std::ceil(span / kStep));
        if (n < 1)
            n = 1;
        if (n > kMaxSamples)
            n = kMaxSamples;

        for (int i = 0; i <= n; ++i)
        {
            float const t = (kEndSkip + span * float(i) / float(n)) / len;
            float const x = ax + dx * t, y = ay + dy * t, z = az + dz * t;
            float const ground = height(x, y, z);
            ++r.samples;
            if (!std::isfinite(ground) || ground <= kInvalidHeight)
                continue;
            float const depth = ground - z;
            if (depth > r.worstDepth)
            {
                r.worstDepth = depth;
                r.x = x; r.y = y; r.z = z;
                if (stopOnCut && depth > kTolerance)
                {
                    r.cuts = true;
                    return r;
                }
            }
        }

        r.cuts = r.worstDepth > kTolerance;
        return r;
    }

    template <class HeightFn>
    inline bool CutsTerrain(float ax, float ay, float az, float bx, float by, float bz, HeightFn height)
    {
        return Check(ax, ay, az, bx, by, bz, height, true).cuts;
    }

    // SWIM_ESCAPE_THROTTLE_20261026 (A)
    // The one segment that may start under the heightmap: a purely vertical,
    // rising exit for a unit that already stands under the terrain. Such a
    // unit has no water and no start polygon, so the only way out is straight
    // up through the floor it is already below. All of these must hold:
    //  - vertical: the horizontal offset is at most kVerticalXY (no sideways
    //    travel, so no new terrain is crossed);
    //  - rising: the end is higher than the start;
    //  - the start is more than kTolerance under the heightmap (a unit that is
    //    not buried keeps the normal rule);
    //  - the end is valid: terrain data present at the end, and the end is at
    //    most kTolerance under the heightmap (the core's water definition).
    // The caller must also make sure the start is the unit's own position.
    constexpr float kVerticalXY = 0.25f;     // yards of horizontal offset allowed

    template <class HeightFn>
    inline bool IsVerticalEscape(float ax, float ay, float az, float bx, float by, float bz, HeightFn height)
    {
        float const dx = bx - ax, dy = by - ay;
        if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(az) || !std::isfinite(bz))
            return false;
        if (dx * dx + dy * dy > kVerticalXY * kVerticalXY)
            return false;
        if (!(bz > az))
            return false;
        float const groundStart = height(ax, ay);
        float const groundEnd = height(bx, by);
        if (!std::isfinite(groundStart) || groundStart <= kInvalidHeight ||
            !std::isfinite(groundEnd) || groundEnd <= kInvalidHeight)
            return false;
        if (!(groundStart - az > kTolerance))
            return false;
        return bz >= groundEnd - kTolerance;
    }
}

#endif
