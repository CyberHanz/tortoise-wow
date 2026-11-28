#pragma once

// ROUTE_ORDER_JOIN_20261121
//
// TravelPath::getNextPoint used to start at the walkable vertex closest in 3D
// to the bot. On a route around a ridge that vertex can sit on the far side:
// it is closer in 3D than the next vertex of the detour, and the spline then
// runs the straight chord through the rock. The destination path still ends
// at the goal, so the stored route looks valid while the launched leg does not.
//
// Land join, for every bot:
// - Within kOnRoute yards of a walkable segment, resume on that segment. The
//   later segment wins when two are equally close. A bot already on the
//   segment's end resumes at that end, so a bot that has reached a vertex is
//   not sent back to the segment start. The caller's projection then walks to
//   the next point when the bot stands between the two ends.
// - Otherwise the bot is off the route. A later vertex may replace the current
//   best only when it is strictly closer and the points in between stay within
//   kChordSlack of the chord (or the step is adjacent, or a non-walkable /
//   other-map point is not crossed). A detour fails that test and the earlier
//   vertex stays, so the bot follows the road instead of the chord.
//
// Transport does not call this (the path starts at its first point). The water
// progress rules run after this index and still only advance in order. No
// teleport.

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace ai
{
    namespace route_order
    {
        // Same order as AiPlayerbot.TooCloseDistance. A bot this close to the
        // polyline is on the route and resumes there, including after a detour.
        constexpr float kOnRoute = 5.0f;

        // Intermediate vertices at least this far from the chord are a detour.
        // A few yards of road curvature still joins the nearer vertex.
        constexpr float kChordSlack = 5.0f;

        struct Vec3
        {
            float x = 0.0f;
            float y = 0.0f;
            float z = 0.0f;
        };

        struct Node
        {
            Vec3 p;
            bool walkable = false;
            bool sameMap = false;
        };

        inline float Distance(Vec3 a, Vec3 b)
        {
            float const dx = a.x - b.x;
            float const dy = a.y - b.y;
            float const dz = a.z - b.z;
            return std::sqrt(dx * dx + dy * dy + dz * dz);
        }

        inline float ProjectOnSegment(Vec3 p, Vec3 a, Vec3 b)
        {
            float const dx = b.x - a.x;
            float const dy = b.y - a.y;
            float const dz = b.z - a.z;
            float const lenSq = dx * dx + dy * dy + dz * dz;
            if (lenSq == 0.0f)
                return 0.0f;
            return ((p.x - a.x) * dx + (p.y - a.y) * dy + (p.z - a.z) * dz) / lenSq;
        }

        inline float DistanceToSegment(Vec3 p, Vec3 a, Vec3 b)
        {
            float const t = ProjectOnSegment(p, a, b);
            if (t <= 0.0f)
                return Distance(p, a);
            if (t >= 1.0f)
                return Distance(p, b);
            Vec3 const q{ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t };
            return Distance(p, q);
        }

        // Index of the vertex getNextPoint should start from, or n when the
        // path has no walkable point on the bot's map (caller keeps its own
        // default). nodeAt(i) is point i of the full path, including specials.
        template <class NodeAt>
        inline int SelectLandStart(std::size_t n, NodeAt nodeAt, Vec3 bot)
        {
            int onRoute = -1;
            float onDist = kOnRoute;
            for (std::size_t i = 0; i + 1 < n; ++i)
            {
                Node const a = nodeAt(i);
                Node const b = nodeAt(i + 1);
                if (!a.walkable || !a.sameMap || !b.walkable || !b.sameMap)
                    continue;

                float const t = ProjectOnSegment(bot, a.p, b.p);
                float const d = DistanceToSegment(bot, a.p, b.p);
                if (d > kOnRoute)
                    continue;

                // On the end vertex the resume point is that vertex. Inside
                // the segment, or before it, the caller projects forward.
                int const join = t >= 1.0f ? int(i) + 1 : int(i);
                bool const closer = onRoute < 0 || d < onDist - 0.05f;
                bool const tieLater = !closer && std::fabs(d - onDist) <= 0.05f && join > onRoute;
                if (closer || tieLater)
                {
                    onRoute = join;
                    onDist = d;
                }
            }
            if (onRoute >= 0)
                return onRoute;

            auto const keepsOrder = [&](int best, int later) -> bool
            {
                bool adjacent = true;
                float worst = 0.0f;
                for (int k = best + 1; k < later; ++k)
                {
                    Node const mid = nodeAt(std::size_t(k));
                    if (!mid.walkable || !mid.sameMap)
                        return false;
                    adjacent = false;
                    worst = std::max(worst, DistanceToSegment(mid.p, bot, nodeAt(std::size_t(later)).p));
                }
                return adjacent || worst <= kChordSlack;
            };

            int best = -1;
            float bestDist = 0.0f;
            for (std::size_t i = 0; i < n; ++i)
            {
                Node const node = nodeAt(i);
                if (!node.walkable || !node.sameMap)
                    continue;
                float const d = Distance(bot, node.p);
                if (best < 0 || (d < bestDist && keepsOrder(best, int(i))))
                {
                    best = int(i);
                    bestDist = d;
                }
            }
            return best < 0 ? int(n) : best;
        }

        // ClipPath compared sqDistance > 125. sqDistance is the squared length,
        // so every step longer than sqrt(125) (~11.2 yard) ended the leg at the
        // previous vertex. On the Redridge face the stored route's first vertex
        // sits on the bot (0.81 yard up) and the next vertex is the road, further
        // than that. The clip kept only the overhead vertex. The launched MovePath
        // was a pure rise, Launch started a spline, and the move was reported as
        // progress. The limit is 125 yards, the same unit as the reactDistance
        // test directly above it.
        //
        // Swimmers keep the historical raw comparison. Their routes rely on a
        // short first leg (a vertical ascent, then the crossing on the next
        // tick). Land movement uses the yard limit so the stored detour is walked.
        constexpr float kLegacyGapSq = 125.f;
        constexpr float kClipGapYards = 125.f;

        inline bool ClipGapExceeds(float gapSq, bool swimmer)
        {
            float const limit = swimmer ? kLegacyGapSq : (kClipGapYards * kClipGapYards);
            return gapSq > limit;
        }

        // tan(52 deg). The mmap marks terrain steeper than the player climb
        // limit as NAV_STEEP_SLOPES (PathFinder createFilter). A segment the
        // yard limit newly keeps (longer than the old ~11.2 yard cut, at most
        // 125 yards) may not climb that steep: the spline would be a straight
        // climb. Short steps are not judged, so stairs and existing short jumps
        // stay. Drops stay with the drop guard. Swimmers are not judged.
        constexpr float kPlayerClimbTan = 1.27994163219f;

        inline bool LongClimbIsTooSteep(float gapSq, float horizontalSq, float dz, bool swimmer)
        {
            if (swimmer || !(dz > 0.0f) || !(gapSq > kLegacyGapSq) || gapSq > kClipGapYards * kClipGapYards)
                return false;
            if (!(horizontalSq > 0.0f))
                return true;
            return dz * dz > horizontalSq * kPlayerClimbTan * kPlayerClimbTan;
        }

        // No horizontal progress: the launched points stay on the bot's vertical
        // line. The Redridge rise was 0.81 yard at the same x/y (logged to 0.01).
        // A few centimeters of sideways movement still counts as progress.
        constexpr float kMinGroundHorizontal = 0.05f;

        inline bool GroundLegLacksHorizontalProgress(float horizontalReach)
        {
            return !(horizontalReach >= kMinGroundHorizontal);
        }

        // Taxi, transport, flight and swimming keep a vertical leg (ascent,
        // deck, flight path). Every other ground leg with no horizontal
        // progress is a failed move, whether or not a spline would start.
        inline bool VerticalGroundLegIsNotProgress(bool onTransport, bool taxiFlying, bool flying, bool swimming, float horizontalReach)
        {
            if (onTransport || taxiFlying || flying || swimming)
                return false;
            return GroundLegLacksHorizontalProgress(horizontalReach);
        }
    }

    // A ground MovePath is progress only when Launch left a running spline.
    // Taxi, transport and flight keep the result they had: their spline is
    // not this ground leg. Point dispatch has its own no-launch check.
    inline bool GroundMovePathRequiresSpline(bool pointDispatch, bool onTransport, bool taxiFlying, bool flying)
    {
        return !pointDispatch && !onTransport && !taxiFlying && !flying;
    }
}
