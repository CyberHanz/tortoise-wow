// RAW_RISE_GUARD_20261123: standalone tests for the rise rule of a point
// dispatch without pathfinding (DropGuard.h). Heights are TEST DATA from
// testbots-live.json / botdiag.log and the offline Detour replay of
// 0013238.mmtile (Barrens Orckennel.wmo); the code has no coordinates.
// g++ -std=c++17 -I src tests/RawRiseGuardTest.cpp
#include "playerbot/DropGuard.h"
#include <cmath>
#include <cstdio>
#include <limits>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace drop_guard;

// Mirror of the DispatchMovement block: launched when no proof is needed, or
// when the complete navmesh walk ends within reach of the raw point.
static bool Launch(float startZ, float endZ, bool walkComplete, float walkEndXY, float walkEndZ)
{
    if (!RawLegNeedsWalkProof(startZ, endZ))
        return true;
    return walkComplete && walkEndXY < kRawRiseReachXY && std::fabs(walkEndZ - endZ) < kRawRiseReachZ;
}

int main()
{
    float const nan = std::numeric_limits<float>::quiet_NaN();

    // --- limits: one walking step, the mmaps' walkableClimb (tile header 1.8) ---
    CHECK(kMaxRawRise == 1.8f);
    CHECK(kRawRiseReachZ == kMaxRawRise);
    CHECK(kRawRiseReachXY == 2.0f);

    // --- no proof needed: level, down (DropGuard's job), up to one step ---
    CHECK(!RawLegNeedsWalkProof(27.7f, 27.7f));
    CHECK(!RawLegNeedsWalkProof(28.4f, 20.0f));
    CHECK(!RawLegNeedsWalkProof(27.5f, 29.25f)); // within one step
    CHECK(RawLegNeedsWalkProof(27.5f, 29.4f));   // just over one step
    CHECK(!RawLegNeedsWalkProof(nan, 31.0f));    // Invalid: CheckLeg refuses it
    CHECK(!RawLegNeedsWalkProof(27.9f, std::numeric_limits<float>::infinity()));

    // --- Barrens 2026-11-23: ground -> Orckennel ledge / roof (live and offline) ---
    // rescue landing 28.4 -> ledge vertex 30.8: Detour path INCOMPLETE, ends 27.93
    CHECK(RawLegNeedsWalkProof(28.4f, 30.8f));
    CHECK(!Launch(28.4f, 30.8f, false, 0.58f, 27.93f));
    // ground 27.7 -> ledge 31.93 (path ends 4.43 yd away, on the ground)
    CHECK(!Launch(27.7f, 31.93f, false, 1.07f, 27.68f));
    // ground 27.7 -> other ledge 32.2 (rise 4.5)
    CHECK(!Launch(27.7f, 32.2f, false, 0.23f, 27.68f));
    // roof (no navmesh on it reachable): walk "complete" to the ground poly below
    // still refused, the end is 7 yd lower than the raw point
    CHECK(!Launch(27.7f, 34.7f, true, 0.3f, 27.7f));

    // --- kept: stairs, ramps, slopes reached by a complete walk ---
    CHECK(Launch(27.7f, 33.0f, true, 0.4f, 32.9f));    // ramp/stairs end on the mesh
    CHECK(Launch(100.0f, 104.0f, true, 1.9f, 102.3f)); // inside both reach limits
    CHECK(!Launch(100.0f, 104.0f, true, 2.1f, 104.0f)); // walk ends too far away
    CHECK(!Launch(100.0f, 104.0f, true, 0.5f, 102.1f)); // walk ends 1.9 lower

    // --- the drop rule is unchanged ---
    CHECK(CheckLeg(30.8f, 27.9f, []() { return false; }).verdict == Verdict::Ok);
    CHECK(CheckLeg(503.9f, 441.4f, []() { return false; }).verdict == Verdict::SegmentDrop);

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
