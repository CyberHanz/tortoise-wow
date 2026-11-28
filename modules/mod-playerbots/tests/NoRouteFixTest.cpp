// NO_ROUTE_FIX_20261027: standalone tests for the getFullPath start-snap policy.
// Positions/offsets are TEST DATA from botdiag.log (t14u); the code has no coordinates.
// g++ -std=c++17 -pthread -I src tests/NoRouteFixTest.cpp
#include "playerbot/NoRouteFix.h"
#include "playerbot/TravelGraphFallback.h"
#include <cstdio>
#include <cstddef>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai;
using no_route_fix::StartState;

static StartState Organic(std::size_t beginSize)
{
    StartState s; s.organic = true; s.sameMap = true; s.beginPathSize = beginSize; return s;
}

// Mirror of getFullPath's decision: returns the path size the M1 fallback sees
// and whether the route search starts from the snapped point.
struct Outcome { bool snapped; std::size_t walkSize; float remaining; };
static Outcome Plan(StartState const& s, bool meshFound, float dx, float dy, float dz, std::size_t snapPathSize, float total, float snapRemaining)
{
    Outcome o{false, s.beginPathSize, s.beginPathSize < 2 ? total : 0.0f};
    if (!no_route_fix::ShouldTrySnap(s)) return o;
    if (!meshFound || !no_route_fix::AcceptSnap(dx, dy, dz)) return o;
    if (!no_route_fix::SnapPathUsable(snapPathSize)) return o;
    o.snapped = true; o.walkSize = snapPathSize; o.remaining = snapRemaining; return o;
}

int main()
{
    // 1. Normal node route / navmesh path that made a step: nothing changes.
    for (std::size_t n : {2u, 3u, 15u, 120u})
        CHECK(!no_route_fix::ShouldTrySnap(Organic(n)));
    CHECK(no_route_fix::NoNavmeshStep(1) && no_route_fix::NoNavmeshStep(0) && !no_route_fix::NoNavmeshStep(2));

    // 2. Off-mesh start (only the start point came back): organic bot may snap.
    CHECK(no_route_fix::ShouldTrySnap(Organic(1)));

    // 3. Transport / taxi / water / other map: never snap.
    { StartState s = Organic(1); s.onTransport = true; CHECK(!no_route_fix::ShouldTrySnap(s)); }
    { StartState s = Organic(1); s.taxiFlight = true;  CHECK(!no_route_fix::ShouldTrySnap(s)); }
    { StartState s = Organic(1); s.inWater = true;     CHECK(!no_route_fix::ShouldTrySnap(s)); }
    { StartState s = Organic(1); s.sameMap = false;    CHECK(!no_route_fix::ShouldTrySnap(s)); }

    // 4. RNDBOT / player: identical to the old code for every combination.
    int rndSnaps = 0;
    for (int m = 0; m < 64; ++m)
    {
        StartState s; s.organic = false; s.sameMap = m & 1; s.beginPathSize = (m & 2) ? 1 : 5;
        s.onTransport = m & 4; s.taxiFlight = m & 8; s.inWater = m & 16;
        Outcome o = Plan(s, true, 0.f, 0.f, -13.9f, 40, 178.f, 0.f);
        if (o.snapped || o.walkSize != s.beginPathSize) ++rndSnaps;
    }
    CHECK(rndSnaps == 0);

    // 5. Column limits (no area data: one window everywhere).
    CHECK(no_route_fix::AcceptSnap(0.4f, -0.2f, -13.9f));   // over the mesh (log: 819,-5006 z19.9 vs 6)
    CHECK(no_route_fix::AcceptSnap(0.0f, 0.0f, 6.5f));      // 3..10 yd under the mesh
    CHECK(no_route_fix::AcceptSnap(3.0f, 3.0f, 49.0f));
    CHECK(!no_route_fix::AcceptSnap(0.0f, 0.0f, 60.0f));    // beyond the MoveTo2 50 yd Z-step guard
    CHECK(!no_route_fix::AcceptSnap(0.0f, 0.0f, -51.0f));
    CHECK(!no_route_fix::AcceptSnap(8.0f, 0.0f, 5.0f));     // outside the 5 yd box
    CHECK(!no_route_fix::AcceptSnap(0.1f, 0.1f, 0.1f));     // same point
    CHECK(no_route_fix::kSnapRange == 5.0f && no_route_fix::kSnapHeight == 50.0f);

    // 6. Snap path must contain a real navmesh step after { bot, mesh point }.
    CHECK(!no_route_fix::SnapPathUsable(2) && no_route_fix::SnapPathUsable(3));

    // 7. 50-200 yd case from the log (Darnassus, 178 yd, walk_remaining == dist):
    //    old code: M1 sees 1 point and 0 progress -> no fallback.
    float const total = 178.2f;
    Outcome old = Plan(Organic(1), false, 0, 0, 0, 0, total, 0);
    CHECK(!old.snapped && !travel_fallback::ShouldUsePartialPath(true, true, total, total - old.remaining, old.walkSize));
    //    new code: snapped, the navmesh path reaches the target -> M1 walk allowed.
    Outcome fixed = Plan(Organic(1), true, 0.3f, 0.2f, -4.1f, 60, total, 2.0f);
    CHECK(fixed.snapped && travel_fallback::ShouldUsePartialPath(true, true, total, total - fixed.remaining, fixed.walkSize));

    // 8. Long distance (> 1000 yd): the snap still gives the node route a start;
    //    the M1 walk limit stays as it was.
    Outcome lng = Plan(Organic(1), true, 0.f, 0.f, -13.9f, 30, 2096.f, 1700.f);
    CHECK(lng.snapped);
    CHECK(!travel_fallback::ShouldUsePartialPath(true, true, 2096.f, 2096.f - lng.remaining, lng.walkSize));

    // 9. Snap found but no mesh step from it: old result kept.
    Outcome dead = Plan(Organic(1), true, 0.f, 0.f, 20.f, 2, 120.f, 0.f);
    CHECK(!dead.snapped && dead.walkSize == 1);

    std::printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
