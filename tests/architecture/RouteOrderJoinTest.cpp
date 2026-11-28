// ROUTE_ORDER_JOIN_20261121: route-order join and the ground-launch predicate.
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>
#include "../../modules/mod-playerbots/src/playerbot/RouteOrderJoin.h"

namespace
{
    int failures = 0;

    void Check(bool ok, char const* what)
    {
        if (!ok)
        {
            std::cerr << "FAIL " << what << "\n";
            ++failures;
        }
    }

    struct Pt
    {
        float x, y, z;
        bool walkable = true;
        bool sameMap = true;
    };

    int Join(std::vector<Pt> const& pts, ai::route_order::Vec3 bot)
    {
        return ai::route_order::SelectLandStart(pts.size(), [&](std::size_t i) -> ai::route_order::Node
        {
            Pt const& p = pts[i];
            return { { p.x, p.y, p.z }, p.walkable, p.sameMap };
        }, bot);
    }
}

int main()
{
    using ai::route_order::Vec3;

    // Ridge: the far vertex is closer in 3D. The road detour stays selected.
    {
        std::vector<Pt> const route{ {-80, 0, 75}, {-200, -80, 70}, {-200, 400, 60}, {15, 20, 95} };
        Check(Join(route, {0, 0, 75}) == 0, "ridge chord must not replace the road");
        Check(Join(route, {15, 20, 95}) == 3, "a bot already on the far vertex resumes there");
    }

    // Mid-route. SelectLandStart returns the segment start; getNextPoint
    // projects from there onto the next point.
    {
        std::vector<Pt> const route{ {0, 0, 0}, {10, 0, 0}, {20, 0, 0}, {30, 0, 0} };
        Check(Join(route, {15, 1, 0}) == 1, "a bot beside a segment resumes at its start");
        Check(Join(route, {10, 0, 0}) == 1, "a bot standing on a vertex resumes on that vertex");
    }

    // Off the route. An intermediate farther than the start and within 5 yards
    // of the chord may be skipped. One farther off the chord may not.
    {
        std::vector<Pt> const kept{ {0, 12, 0}, {13, 3, 0}, {10, 0, 0} };
        Check(Join(kept, {0, 0, 0}) == 2, "a point within chord slack may be joined");
        std::vector<Pt> const refused{ {0, 12, 0}, {14, 5, 0}, {10, 0, 0} };
        Check(Join(refused, {0, 0, 0}) == 0, "a point outside chord slack must not skip the route");
    }

    // A closer walkable point past a transport node is not a land join.
    {
        std::vector<Pt> const route{ {0, 0, 0}, {5, 0, 0, false, true}, {8, 0, 0} };
        Check(Join(route, {8, 1, 0}) == 0, "a special node stays in front of a closer walk point");
    }

    // ROUTE_CLIP_GAP_20261121. 12 yards is past the old raw-125 cut and inside
    // the 125-yard limit. A swimmer keeps the old cut. A long climb steeper
    // than 52 degrees is refused; a short stair and a drop are not. A rise
    // with no horizontal movement is not a successful ground leg.
    {
        float const twelve = 12.0f * 12.0f;
        float const far = 130.0f * 130.0f;
        Check(!ai::route_order::ClipGapExceeds(twelve, false), "a 12-yard land step is inside the gap");
        Check(ai::route_order::ClipGapExceeds(twelve, true), "a swimmer keeps the historical gap");
        Check(ai::route_order::ClipGapExceeds(far, false), "a step past 125 yards is still a gap");

        float const roadSq = 20.0f * 20.0f + 2.0f * 2.0f;
        Check(!ai::route_order::LongClimbIsTooSteep(roadSq, 20.0f * 20.0f, 2.0f, false),
            "a long gentle road is walkable");
        float const cliffSq = 20.0f * 20.0f + 40.0f * 40.0f;
        Check(ai::route_order::LongClimbIsTooSteep(cliffSq, 20.0f * 20.0f, 40.0f, false),
            "a long climb steeper than 52 degrees is not walkable");
        Check(!ai::route_order::LongClimbIsTooSteep(cliffSq, 20.0f * 20.0f, 40.0f, true),
            "a swimmer is not judged by the climb limit");
        float const stairSq = 2.0f * 2.0f + 3.0f * 3.0f;
        Check(!ai::route_order::LongClimbIsTooSteep(stairSq, 2.0f * 2.0f, 3.0f, false),
            "a short steep step stays, stairs and short jumps included");
        Check(!ai::route_order::LongClimbIsTooSteep(20.0f * 20.0f + 20.0f * 20.0f, 20.0f * 20.0f, -20.0f, false),
            "a drop is not a climb");

        Check(ai::route_order::VerticalGroundLegIsNotProgress(false, false, false, false, 0.0f),
            "a vertical ground leg is not progress");
        Check(!ai::route_order::VerticalGroundLegIsNotProgress(false, false, false, false, 2.0f),
            "a sidestep is progress");
        Check(!ai::route_order::VerticalGroundLegIsNotProgress(true, false, false, false, 0.0f),
            "transport keeps a vertical leg");
        Check(!ai::route_order::VerticalGroundLegIsNotProgress(false, true, false, false, 0.0f),
            "taxi keeps a vertical leg");
        Check(!ai::route_order::VerticalGroundLegIsNotProgress(false, false, true, false, 0.0f),
            "flight keeps a vertical leg");
        Check(!ai::route_order::VerticalGroundLegIsNotProgress(false, false, false, true, 0.0f),
            "a swimmer keeps a vertical leg");
    }

    Check(ai::GroundMovePathRequiresSpline(false, false, false, false), "a ground MovePath needs a spline");
    Check(!ai::GroundMovePathRequiresSpline(true, false, false, false), "point dispatch is unchanged");
    Check(!ai::GroundMovePathRequiresSpline(false, true, false, false), "transport keeps its launch");
    Check(!ai::GroundMovePathRequiresSpline(false, false, true, false), "taxi keeps its launch");
    Check(!ai::GroundMovePathRequiresSpline(false, false, false, true), "flight keeps its launch");

    if (failures)
    {
        std::cerr << failures << " route-order checks failed\n";
        return 1;
    }
    std::cout << "Route order join passed.\n";
    return 0;
}
