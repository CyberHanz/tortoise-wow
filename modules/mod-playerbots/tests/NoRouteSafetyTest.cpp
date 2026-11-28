// NO_ROUTE_SAFETY_20261027: standalone tests for the safety rules on the
// NO_ROUTE_FIX_20261027 start snap (bot -> mesh point is one straight spline leg).
// Offsets are TEST DATA from botdiag.log / the offline probe (t15u); the code has no coordinates.
// Fails against the plain NO_ROUTE_FIX (no ClassifySnapHeight/DecideSnap/FormatSnapOutcome).
// g++ -std=c++17 -pthread -I src tests/NoRouteSafetyTest.cpp
#include "playerbot/NoRouteFix.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstddef>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace no_route_fix;

static StartState Organic(std::size_t beginSize)
{
    StartState s; s.organic = true; s.sameMap = true; s.beginPathSize = beginSize; return s;
}

// Mirror of the getFullPath snap block (TravelNode.cpp): order is gate -> mesh point ->
// AcceptSnap -> height -> one LOS ray -> snap path. Counts how often LOS / path would run.
struct Run { SnapOutcome outcome; bool snapped; int losCalls; int pathCalls; };
static Run Plan(StartState const& s, bool meshFound, float dx, float dy, float dz, bool losClear, std::size_t snapPathSize)
{
    Run r{SnapOutcome::None, false, 0, 0};
    if (!s.organic) return r;                       // eligible synthetic bot
    if (!ShouldTrySnap(s)) return r;
    r.outcome = SnapOutcome::Fail;
    if (!meshFound || !AcceptSnap(dx, dy, dz)) return r;
    r.outcome = ClassifySnapHeight(dz);
    if (r.outcome != SnapOutcome::Ok) return r;
    ++r.losCalls;
    std::size_t size = 0;
    if (losClear) { ++r.pathCalls; size = snapPathSize; }
    r.outcome = DecideSnap(dz, losClear, SnapPathUsable(size));
    r.snapped = r.outcome == SnapOutcome::Ok;
    return r;
}

static bool Text(SnapOutcome o, float dz, char const* want)
{
    char buf[24];
    FormatSnapOutcome(buf, sizeof(buf), o, dz);
    return std::strcmp(buf, want) == 0;
}

int main()
{
    // thresholds: navmesh walkableClimb 1.8, core fall damage starts at 14.57
    CHECK(kMaxSnapUp == 1.8f);
    CHECK(kMaxSnapFall == 14.5f && kMaxSnapFall < 14.57f);
    CHECK(kSnapHeight == 50.0f); // NO_ROUTE_FIX search column unchanged

    // 1. snap up above the threshold rejected (Ironforge A1 case: mesh 20+ yd above)
    CHECK(ClassifySnapHeight(+24.3f) == SnapOutcome::RejectUp);
    CHECK(ClassifySnapHeight(+1.81f) == SnapOutcome::RejectUp);
    CHECK(ClassifySnapHeight(+3.1f) == SnapOutcome::RejectUp);   // just above FindWalkPoly's 3 yd
    CHECK(ClassifySnapHeight(+1.8f) == SnapOutcome::Ok);
    CHECK(ClassifySnapHeight(+0.6f) == SnapOutcome::Ok);
    {
        Run r = Plan(Organic(1), true, 0.3f, 0.2f, +24.3f, true, 5); // LOS "clear" (terrain) still rejected
        CHECK(r.outcome == SnapOutcome::RejectUp && !r.snapped && r.losCalls == 0 && r.pathCalls == 0);
        CHECK(Text(r.outcome, 24.3f, "reject_up_+24.3"));
    }

    // 2. fall within the limit OK (Sparkwater A2 case dz -14.0), too deep rejected
    {
        Run r = Plan(Organic(1), true, 0.0f, 0.0f, -14.0f, true, 6);
        CHECK(r.outcome == SnapOutcome::Ok && r.snapped && r.losCalls == 1 && r.pathCalls == 1);
        CHECK(Text(r.outcome, -14.0f, "ok_-14.0"));
    }
    CHECK(ClassifySnapHeight(-14.5f) == SnapOutcome::Ok);
    CHECK(ClassifySnapHeight(-14.6f) == SnapOutcome::RejectFall);
    {
        Run r = Plan(Organic(1), true, 1.0f, 0.0f, -32.7f, true, 6);
        CHECK(r.outcome == SnapOutcome::RejectFall && !r.snapped && r.losCalls == 0 && r.pathCalls == 0);
        CHECK(Text(r.outcome, -32.7f, "reject_fall_-32.7"));
    }

    // 3. LOS blocked rejected (wall/floor between bot and mesh point), no extra path query
    {
        Run r = Plan(Organic(1), true, 3.0f, 2.0f, -4.0f, false, 6);
        CHECK(r.outcome == SnapOutcome::RejectLos && !r.snapped && r.losCalls == 1 && r.pathCalls == 0);
        CHECK(Text(r.outcome, -4.0f, "reject_los"));
    }
    {
        Run r = Plan(Organic(1), true, 3.0f, 0.0f, +1.0f, false, 6);
        CHECK(r.outcome == SnapOutcome::RejectLos && !r.snapped);
    }
    // LOS clear but no usable snap path -> fail (old M1 behaviour)
    {
        Run r = Plan(Organic(1), true, 0.0f, 0.0f, -2.0f, true, 2);
        CHECK(r.outcome == SnapOutcome::Fail && !r.snapped);
        CHECK(Text(r.outcome, -2.0f, "fail"));
    }
    // no mesh point / not enough movement -> fail
    CHECK(Plan(Organic(1), false, 0, 0, 0, true, 6).outcome == SnapOutcome::Fail);
    CHECK(Plan(Organic(1), true, 0.1f, 0.1f, 0.1f, true, 6).outcome == SnapOutcome::Fail);
    CHECK(ClassifySnapHeight(std::nanf("")) == SnapOutcome::Fail);
    CHECK(DecideSnap(+5.0f, true, true) == SnapOutcome::RejectUp);   // height wins over LOS/path
    CHECK(DecideSnap(-20.0f, true, true) == SnapOutcome::RejectFall);
    CHECK(DecideSnap(-1.0f, false, true) == SnapOutcome::RejectLos);
    CHECK(DecideSnap(-1.0f, true, true) == SnapOutcome::Ok);

    // 4. normal route (navmesh made a step), transport, taxi and water: untouched (none)
    {
        Run r = Plan(Organic(4), true, 0.0f, 0.0f, -1.0f, true, 6);
        CHECK(r.outcome == SnapOutcome::None && !r.snapped && r.losCalls == 0);
        StartState t = Organic(1); t.onTransport = true;
        StartState x = Organic(1); x.taxiFlight = true;
        StartState w = Organic(1); w.inWater = true;
        StartState m = Organic(1); m.sameMap = false;
        CHECK(Plan(t, true, 0, 0, -1.0f, true, 6).outcome == SnapOutcome::None);
        CHECK(Plan(x, true, 0, 0, -1.0f, true, 6).outcome == SnapOutcome::None);
        CHECK(Plan(w, true, 0, 0, -1.0f, true, 6).outcome == SnapOutcome::None);
        CHECK(Plan(m, true, 0, 0, -1.0f, true, 6).outcome == SnapOutcome::None);
        CHECK(Text(SnapOutcome::None, 0.0f, "none"));
    }

    // 5. RNDBOT / player: not organic, nothing runs
    {
        StartState s; s.sameMap = true; s.beginPathSize = 1;
        Run r = Plan(s, true, 0.0f, 0.0f, -1.0f, true, 6);
        CHECK(r.outcome == SnapOutcome::None && !r.snapped && r.losCalls == 0 && r.pathCalls == 0);
    }

    // diag text fits the 24-byte buffer for the widest value the 50 yd column can give
    {
        char buf[24];
        FormatSnapOutcome(buf, sizeof(buf), SnapOutcome::RejectFall, -50.0f);
        CHECK(std::strcmp(buf, "reject_fall_-50.0") == 0);
        CHECK(Text(SnapOutcome::RejectUp, 49.96f, "reject_up_+50.0"));
        CHECK(Text(SnapOutcome::Ok, 1.8f, "ok_+1.8"));
    }

    std::printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
