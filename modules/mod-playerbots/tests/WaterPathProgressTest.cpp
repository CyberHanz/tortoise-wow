// Standalone C++17 test. Add modules/mod-playerbots/src/playerbot to the include path.
// GHOST_WATER_PATH_PROGRESS_20261120 helpers. Route selection and clipping with
// the production TravelPath code, and the real Lordamere navmesh, are covered
// by WaterPathRouteTest.py.
#include "WaterPathProgress.h"

#include <cmath>
#include <cstdio>

// Independent of NDEBUG.
#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); return 1; } } while (0)

using namespace ai::water_path;

int main()
{
    // Lordamere: swimmer 929.333,924.533,30.931 above navmesh vertex
    // 929.333,924.533,25.254 (tile 0003030), water 32.931.
    CHECK(StandsAbove(0.0f, 0.0f, 25.254f - 30.931f));
    CHECK(StandsAbove(0.3f, 0.3f, -5.0f));
    CHECK(!StandsAbove(0.6f, 0.0f, -5.0f));
    // A point level with or above the bot is never "stood above".
    CHECK(!StandsAbove(0.0f, 0.0f, 0.0f));
    CHECK(!StandsAbove(0.0f, 0.0f, 2.0f));

    // Horizontal projection: between, before, past, degenerate.
    CHECK(std::fabs(Project2D(927.2f, 924.8f, 929.333f, 924.533f, 925.067f, 925.067f) - 0.5f) < 0.05f);
    CHECK(Project2D(931.0f, 924.3f, 929.333f, 924.533f, 925.067f, 925.067f) < 0.0f);
    CHECK(Project2D(925.067f, 925.067f, 929.333f, 924.533f, 925.067f, 925.067f) >= 0.999f);
    CHECK(Project2D(1, 1, 2, 2, 2, 2) == 0.0f);

    float const recalc = 0.1f;
    // The fake move: surface lift straight above a surface swimmer (rise 2.5),
    // request 789 yards away.
    CHECK(SurfaceRiseOnlyLeg(true, 0.0f, 2.5f, 789.0f, recalc));
    // Native ascent from depth: the bot is under water, not at the surface.
    CHECK(!SurfaceRiseOnlyLeg(false, 0.0f, 9.0f, 20.0f, recalc));
    // Dive from the surface: the leg goes down.
    CHECK(!SurfaceRiseOnlyLeg(true, 0.0f, -10.0f, 15.0f, recalc));
    // Any horizontal length is movement.
    CHECK(!SurfaceRiseOnlyLeg(true, 4.3f, 2.5f, 789.0f, recalc));
    // Request reached horizontally: not this rule's business.
    CHECK(!SurfaceRiseOnlyLeg(true, 0.0f, 2.5f, 0.05f, recalc));

    std::puts("PASS WaterPathProgressTest");
    return 0;
}
