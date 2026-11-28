// LAVA_RING_FIX_20261028: standalone tests for LavaRingFix.h.
// Heights are TEST DATA: the core's own vmap code (WorldModel/ModelInstance,
// unchanged) replayed on the live Ironforge vmap (t17c harness) and the live
// botdiag.log/testbots-live.json of 2026-10-28. The code has no coordinates.
// Fails against the tree without LavaRingFix.h (BUILD_FAIL).
// g++ -std=c++17 -pthread -I src tests/LavaRingFixTest.cpp
#include "playerbot/LavaRingFix.h"
#include "playerbot/DropGuard.h"
#include "playerbot/OrganicQuestDiag.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool Near(float a, float b) { return std::fabs(a - b) < 0.01f; }

// ResolveWalkZ as wired: core result, then the correction only when it was
// lowered by more than kCheckBelow (ground is then queried once).
static float Resolve(float planned, float coreResolved, float ground, int* queries = nullptr)
{
    if (!ground_resolve::NeedsCheck(planned, coreResolved))
        return coreResolved;
    if (queries)
        ++*queries;
    return ground_resolve::Correct(coreResolved, ground);
}

int main()
{
    using namespace ground_resolve;
    float const nan = std::numeric_limits<float>::quiet_NaN();

    // --- core replay (planned, ground=GetHeightStatic, core resolved) ---
    // Commons floor over lava ring group 64: liquid status ABOVE_WATER, level 421.23 - 2.
    CHECK(Near(Resolve(503.8f, 419.23f, 501.66f), 501.66f));
    // Commons floor over group 61 (Gnumitlosh/Ykal route) and 62 (Bicidis point 28/49).
    CHECK(Near(Resolve(502.3f, 419.23f, 501.66f), 501.66f));
    CHECK(Near(Resolve(504.5f, 419.23f, 503.76f), 503.76f));
    // Group 8 (tilted magma 431.83): live resolved 429.8.
    CHECK(Near(Resolve(502.3f, 429.83f, 501.66f), 501.66f));
    // Grate (metal grid, 483.16) at the GM spot -4927.8,-925.5: resolved 419.23.
    CHECK(Near(Resolve(483.16f, 419.23f, 483.16f), 483.16f));
    CHECK(Near(Resolve(483.7f, 419.23f, 483.16f), 483.16f));
    // In-place jump landing on the grate: DoJump resolves dest.z + 0.5.
    CHECK(Near(Resolve(483.66f, 419.23f, 483.16f), 483.16f));

    // --- after the correction the drop rule sees a normal step ---
    {
        float const planned[3] = { 483.16f, 483.16f, 483.7f };
        float const resolved[3] = { 483.16f, Resolve(483.16f, 419.23f, 483.16f), Resolve(483.7f, 419.23f, 483.16f) };
        CHECK(drop_guard::Check(483.16f, planned, resolved, 3, [](std::size_t) { return false; }).verdict == drop_guard::Verdict::Ok);
        float const rawResolved[3] = { 483.16f, 419.23f, 419.23f };
        CHECK(drop_guard::Check(483.16f, planned, rawResolved, 3, [](std::size_t) { return false; }).verdict == drop_guard::Verdict::SnapDrop);
    }
    // A real opening stays a drop: navmesh corner over the gap (-4977.8,-973.3),
    // planned 503.4, ground below = grate 483.16, core 419.23 -> 483.16, still 20 yd.
    {
        float const z = Resolve(503.4f, 419.23f, 483.16f);
        CHECK(Near(z, 483.16f));
        float const planned[2] = { 501.9f, 503.4f };
        float const resolved[2] = { 501.9f, z };
        CHECK(drop_guard::Check(501.9f, planned, resolved, 2, [](std::size_t) { return false; }).verdict == drop_guard::Verdict::SnapDrop);
    }
    // A true void above the basin (no floor; ground is the basin bottom 415.85):
    // magma level - 2 (419.23) lies above that ground -> unchanged, guard declines.
    CHECK(Near(Resolve(501.7f, 419.23f, 415.85f), 419.23f));

    // --- real water is untouched ---
    CHECK(Near(Resolve(30.0f, 18.0f, 10.0f), 18.0f));   // above a lake: level-2 above the bottom
    CHECK(Near(Resolve(5.0f, 8.0f, 0.0f), 8.0f));        // swimmer under the surface
    // --- normal ground: no extra query ---
    {
        int q = 0;
        CHECK(Near(Resolve(502.2f, 501.66f, 501.66f, &q), 501.66f));
        CHECK(Near(Resolve(501.66f, 501.66f, 0.0f, &q), 501.66f));
        CHECK(Near(Resolve(500.0f, 498.5f, 0.0f, &q), 498.5f)); // 1.5 lower: step/slope
        CHECK(q == 0);
        CHECK(Near(Resolve(503.8f, 419.23f, 501.66f, &q), 501.66f));
        CHECK(q == 1);
    }
    CHECK(!NeedsCheck(500.0f, 498.0f));                  // exactly kCheckBelow
    CHECK(NeedsCheck(500.0f, 497.9f));
    CHECK(!NeedsCheck(498.0f, 500.0f));                  // raised: never checked
    CHECK(!NeedsCheck(nan, 1.0f) && !NeedsCheck(1.0f, nan));
    // invalid / missing ground keeps the core result
    CHECK(Near(Correct(419.23f, -200000.0f), 419.23f));
    CHECK(Near(Correct(419.23f, kInvalidHeight), 419.23f));
    CHECK(Near(Correct(419.23f, nan), 419.23f));
    CHECK(std::isnan(Correct(nan, 501.66f)));
    // never lowers
    CHECK(Near(Correct(501.66f, 419.23f), 501.66f));

    // --- env_heartbeat ---
    using namespace env_heartbeat;
    Gate g; g.organic = true; g.inWorld = true; g.atRest = true;
    CHECK(Applies(g));
    { Gate h = g; h.organic = false; CHECK(!Applies(h)); }       // RNDBOT / real player: never
    { Gate h = g; h.inWorld = false; CHECK(!Applies(h)); }
    { Gate h = g; h.teleporting = true; CHECK(!Applies(h)); }
    { Gate h = g; h.onTransport = true; CHECK(!Applies(h)); }
    { Gate h = g; h.taxiFlight = true; CHECK(!Applies(h)); }
    { Gate h = g; h.atRest = false; CHECK(!Applies(h)); }          // moving / jumping: the spline reports itself
    {
        int applied = 0;
        for (int m = 0; m < 64; ++m)
        {
            Gate h; h.organic = false; h.inWorld = m & 1; h.teleporting = m & 2; h.onTransport = m & 4; h.taxiFlight = m & 8; h.atRest = m & 16;
            if (Applies(h)) ++applied;
        }
        CHECK(applied == 0);
    }
    // Thelkugil: loaded at 419.23 in the magma, never moved -> one report.
    Reported none;
    CHECK(Due(none, 0, -4966.5f, -941.4f, 419.23f));
    Reported r = Remember(0, -4966.5f, -941.4f, 419.23f);
    CHECK(r.valid && r.mapId == 0);
    CHECK(!Due(r, 0, -4966.5f, -941.4f, 419.23f));               // stays: no further report
    CHECK(!Due(r, 0, -4966.52f, -941.38f, 419.25f));             // jitter under 5 cm
    CHECK(Due(r, 0, -4966.5f, -941.4f, 483.16f));                // relocated (jump landing)
    CHECK(Due(r, 0, -4960.0f, -941.4f, 419.23f));
    CHECK(Due(r, 1, -4966.5f, -941.4f, 419.23f));                // other map, same numbers
    CHECK(!Due(none, 0, nan, 0.0f, 0.0f));

    // --- diagnostics ---
    CHECK(std::strcmp(ai::organic_diag::KindName(ai::organic_diag::Kind::GroundFix), "GROUND_FIX") == 0);
    CHECK(std::strcmp(ai::organic_diag::KindName(ai::organic_diag::Kind::DropGuard), "DROP_GUARD") == 0);
    CHECK(ai::organic_diag::IntervalFor(ai::organic_diag::Kind::GroundFix) == ai::organic_diag::kIntervalMs);
    CHECK(ai::organic_diag::Key(1, ai::organic_diag::Kind::GroundFix, 7) != ai::organic_diag::Key(1, ai::organic_diag::Kind::DropGuard, 7));
    // existing limits unchanged
    CHECK(drop_guard::kMaxDrop == 14.5f);

    std::printf("%s (%d failures)\n", failures ? "FAILED" : "OK", failures);
    return failures ? 1 : 0;
}
