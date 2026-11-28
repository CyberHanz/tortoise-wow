// DROP_GUARD_20261028: standalone tests for the drop rule in DispatchMovement.
// Heights are TEST DATA from botdiag.log / testbots-live.json / the offline Ironforge
// geometry replay (t16c); the code has no coordinates. Fails against the tree without
// DropGuard.h (BUILD_FAIL).
// g++ -std=c++17 -pthread -I src tests/DropGuardTest.cpp
#include "playerbot/DropGuard.h"
#include "playerbot/OrganicQuestDiag.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace drop_guard;

static auto const kDry = [](std::size_t) { return false; };
static auto const kWet = [](std::size_t) { return true; };

// Mirror of DispatchMovement's MovePath block: point 0 is the live position, the
// planned heights are taken before UpdateAllowedPositionZ, the resolved after.
static Result Path(float live, std::vector<float> planned, std::vector<float> resolved, bool wet = false)
{
    if (wet)
        return Check(live, planned.data(), resolved.data(), planned.size(), kWet);
    return Check(live, planned.data(), resolved.data(), planned.size(), kDry);
}

static Gate Organic() { Gate g; g.organic = true; return g; }

int main()
{
    // --- limits ---
    CHECK(kMaxDrop == 14.5f);
    CHECK(kMaxDrop == no_route_fix::kMaxSnapFall); // one harmless-fall limit for snap and dispatch

    // --- gate: organic ground movement only ---
    CHECK(Applies(Organic()));
    { Gate g = Organic(); g.organic = false; CHECK(!Applies(g)); }            // RNDBOT / real player: untouched
    { Gate g = Organic(); g.onTransport = true; CHECK(!Applies(g)); }
    { Gate g = Organic(); g.taxiFlight = true; CHECK(!Applies(g)); }
    { Gate g = Organic(); g.flying = true; CHECK(!Applies(g)); }
    { Gate g = Organic(); g.swimming = true; CHECK(!Applies(g)); }
    {
        int organicFalse = 0, applied = 0;
        for (int m = 0; m < 32; ++m)
        {
            Gate g; g.organic = m & 1; g.onTransport = m & 2; g.taxiFlight = m & 4; g.flying = m & 8; g.swimming = m & 16;
            if (!g.organic) { ++organicFalse; if (Applies(g)) ++applied; }
        }
        CHECK(organicFalse == 16 && applied == 0); // no non-organic combination is ever judged
    }

    // --- normal movement is unchanged ---
    // Ironforge Commons, navmesh points (+0.5 smooth path), snap only to the floor.
    CHECK(Path(501.7f, {501.7f, 502.2f, 502.1f, 503.9f}, {501.7f, 501.7f, 501.7f, 503.9f}).verdict == Verdict::Ok);
    // Ramp down to the forge ring: 501.9 -> 498.2 -> 496.2 -> 483.2 (Detour corners, t16c replay)
    CHECK(Path(501.9f, {501.9f, 498.2f, 496.2f, 483.2f}, {501.9f, 498.2f, 496.2f, 483.2f}).verdict == Verdict::Ok);
    // Climbing is never judged here (NO_ROUTE_SAFETY covers the snap up).
    CHECK(Path(415.9f, {415.9f, 501.7f}, {415.9f, 501.7f}).verdict == Verdict::Ok);
    // Sparkwater: the NO_ROUTE_SAFETY ok_-14.0 leg (z 19.9 -> 5.9) still passes.
    CHECK(Path(19.9f, {19.9f, 5.9f, 6.0f}, {19.9f, 5.9f, 6.0f}).verdict == Verdict::Ok);
    // Exactly the limit passes, just above fails.
    CHECK(Path(100.0f, {100.0f, 85.5f}, {100.0f, 85.5f}).verdict == Verdict::Ok);
    CHECK(Path(100.0f, {100.0f, 85.4f}, {100.0f, 85.4f}).verdict == Verdict::SegmentDrop);
    // A long walk down a slope in small legs is fine; only one leg is judged at a time.
    {
        std::vector<float> z;
        for (int i = 0; i <= 20; ++i) z.push_back(500.0f - 4.0f * i); // 80 yd down in 4 yd steps
        CHECK(Path(500.0f, z, z).verdict == Verdict::Ok);
    }
    // Empty / single point: nothing to launch beyond the live position.
    CHECK(Path(501.7f, {}, {}).verdict == Verdict::Ok);
    CHECK(Path(501.7f, {501.7f}, {419.2f}).verdict == Verdict::Ok); // point 0 is the live position, never judged

    // --- Ironforge magma basin (WMO groups 62/64): floor 501.7, basin 415.9, magma 421.2, swim snap 419.2 ---
    // A raw point over/under the floor resolved into the basin: snap drop.
    {
        Result r = Path(501.7f, {501.7f, 502.0f, 499.0f}, {501.7f, 501.7f, 419.2f});
        CHECK(r.verdict == Verdict::SnapDrop);
        CHECK(r.index == 2);
        CHECK(std::fabs(r.drop - 79.8f) < 0.05f);
    }
    // Corpse / unit already in the basin (z 441.4 planned, swim snap 419.2): first leg from the floor.
    {
        Result r = Path(507.2f, {507.2f, 441.4f}, {507.2f, 419.2f});
        CHECK(r.verdict == Verdict::SnapDrop); // 22.2 snap is the first broken rule
        CHECK(r.index == 1);
    }
    // Planned and resolved equal (target at 441.4 is mid-air but not snapped): leg drop.
    {
        Result r = Path(503.9f, {503.9f, 441.4f}, {503.9f, 441.4f});
        CHECK(r.verdict == Verdict::SegmentDrop);
        CHECK(std::fabs(r.drop - 62.5f) < 0.05f);
    }
    // Javias 21:19:06 -> 21:19:20: 503.9 on the floor, 471.0 fourteen seconds later.
    CHECK(Path(503.9f, {503.9f, 503.9f, 419.2f}, {503.9f, 503.9f, 419.2f}).verdict == Verdict::SegmentDrop);
    // Forge lower ring (483.2) into the magma: still a fall.
    CHECK(Path(483.2f, {483.2f, 483.2f, 419.2f}, {483.2f, 483.2f, 419.2f}).verdict == Verdict::SegmentDrop);
    // Magma never counts as safe water (the caller asks only for broken legs).
    {
        int asked = 0;
        auto magma = [&](std::size_t) { ++asked; return false; };
        std::vector<float> p = {501.7f, 501.7f, 501.7f, 419.2f};
        Result r = Check(501.7f, p.data(), p.data(), p.size(), magma);
        CHECK(r.verdict == Verdict::SegmentDrop && asked == 1);
    }
    // Liquid test only runs for a broken leg (cost: zero on normal paths).
    {
        int asked = 0;
        auto count = [&](std::size_t) { ++asked; return false; };
        std::vector<float> p = {501.7f, 501.6f, 501.5f, 503.9f};
        Check(501.7f, p.data(), p.data(), p.size(), count);
        CHECK(asked == 0);
    }

    // --- water/ocean breaks the fall: a dive is allowed ---
    CHECK(Path(20.0f, {20.0f, -15.0f}, {20.0f, -15.0f}, true).verdict == Verdict::Ok);
    CHECK(Path(30.0f, {30.0f, 30.0f}, {30.0f, -2.0f}, true).verdict == Verdict::Ok);

    // --- the live start matters, not the snapped point 0 ---
    // Bot stands mid-air in the basin at 470: point 0 resolves to 419.2, the leg is judged from 470.
    CHECK(Path(470.0f, {470.0f, 465.0f}, {419.2f, 465.0f}).verdict == Verdict::Ok);
    CHECK(Path(470.0f, {470.0f, 419.2f}, {419.2f, 419.2f}).verdict == Verdict::SegmentDrop);

    // --- non-finite heights never launch ---
    CHECK(Path(std::numeric_limits<float>::quiet_NaN(), {0.0f, 1.0f}, {0.0f, 1.0f}).verdict == Verdict::Invalid);
    CHECK(Path(10.0f, {10.0f, std::numeric_limits<float>::infinity()}, {10.0f, 10.0f}).verdict == Verdict::Invalid);
    CHECK(Path(10.0f, {10.0f, 10.0f}, {10.0f, std::numeric_limits<float>::quiet_NaN()}).verdict == Verdict::Invalid);

    // --- single straight leg (point dispatch without pathfinding) ---
    CHECK(CheckLeg(501.7f, 501.0f, []() { return false; }).verdict == Verdict::Ok);
    CHECK(CheckLeg(503.9f, 441.4f, []() { return false; }).verdict == Verdict::SegmentDrop);
    CHECK(CheckLeg(20.0f, -10.0f, []() { return true; }).verdict == Verdict::Ok);
    CHECK(CheckLeg(19.9f, 6.0f, []() { return false; }).verdict == Verdict::Ok);

    // --- diagnostics ---
    CHECK(std::strcmp(VerdictName(Verdict::Ok), "ok") == 0);
    CHECK(std::strcmp(VerdictName(Verdict::SnapDrop), "snap_drop") == 0);
    CHECK(std::strcmp(VerdictName(Verdict::SegmentDrop), "segment_drop") == 0);
    CHECK(std::strcmp(VerdictName(Verdict::Invalid), "invalid") == 0);
    CHECK(std::strcmp(ai::organic_diag::KindName(ai::organic_diag::Kind::DropGuard), "DROP_GUARD") == 0);
    CHECK(ai::organic_diag::IntervalFor(ai::organic_diag::Kind::DropGuard) == ai::organic_diag::kIntervalMs);
    CHECK(ai::organic_diag::Key(1, ai::organic_diag::Kind::DropGuard, 7) != ai::organic_diag::Key(1, ai::organic_diag::Kind::SwimTerrain, 7));

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
