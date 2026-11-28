// SWIM_TERRAIN_GUARD_20261026 / SWIM_ESCAPE_THROTTLE_20261026: standalone test for the pure rule in
// src/game/Maps/SwimTerrainGuard.h. Numbers below are TEST DATA taken offline
// from data-7272-new/maps (Blackstone Island, map 1); the rule has no ids.
// g++ -std=c++17 -I src/game/Maps modules/mod-playerbots/tests/SwimTerrainGuardTest.cpp -o /tmp/stg && /tmp/stg
#include "SwimTerrainGuard.h"
#include <cmath>
#include <cstdio>
#include <vector>
#include <limits>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace SwimTerrainGuard;

// Real ADT heights every 1 yd (2D) along the swim line between two swimmable
// sea spawns on the NW coast: (-674.968,-7158.49,-11.82) -> (-667.165,-7278.44,-14.89).
static const std::vector<float> kProfile = { -12.92,-12.92,-12.92,-12.92,-12.92,-12.85,-12.77,-12.7,-12.6,-12.3,-12.01,-11.73,-11.48,-11.18,-10.95,-10.75,-10.61,-10.54,-10.49,-10.47,-10.53,-10.61,-10.64,-10.65,-10.68,-10.71,-10.6,-10.47,-10.35,-10.23,-10.09,-9.96,-9.83,-9.71,-9.58,-9.46,-9.34,-9.22,-9.1,-8.98,-8.86,-8.68,-8.57,-8.51,-8.4,-8.27,-8.14,-8.05,-7.94,-7.83,-7.72,-7.61,-7.5,-7.39,-7.28,-7.09,-6.89,-6.69,-6.5,-6.17,-5.83,-5.49,-5.15,-4.85,-4.58,-4.31,-4.04,-3.95,-4.08,-4.21,-4.34,-4.63,-5.1,-5.6,-6.09,-6.61,-7.06,-7.53,-8.01,-8.42,-8.78,-9.08,-9.38,-9.5,-9.72,-9.87,-9.9,-9.76,-9.83,-10.03,-10.08,-10.14,-10.35,-10.73,-11.07,-11.38,-11.73,-12.21,-12.62,-12.79,-12.96,-13.15,-13.26,-13.26,-13.24,-13.37,-13.44,-13.45,-13.44,-13.63,-13.81,-13.95,-14.0,-14.17,-14.35,-14.49,-14.59,-14.63,-14.73,-14.81,-14.89 };
static const float AX = -674.968f, AY = -7158.49f, AZ = -11.8223f, BX = -667.165f, BY = -7278.44f, BZ = -14.8873f;

static float ProfileHeight(float x, float y)
{
    float const len = std::hypot(BX - AX, BY - AY);
    float const d = std::hypot(x - AX, y - AY);
    float const pos = d / len * float(kProfile.size() - 1);
    int i = int(pos);
    if (i < 0) i = 0;
    if (i >= int(kProfile.size()) - 1) return kProfile.back();
    float const f = pos - float(i);
    return kProfile[i] * (1.0f - f) + kProfile[i + 1] * f;
}

template<class HeightFn>
static auto SampleGround(HeightFn height)
{
    return [height](float x, float y, float) { return height(x, y); };
}

int main()
{
    auto flat = [](float, float) { return -10.0f; };
    // 1. normal water route above a flat seabed: allowed (existing water navigation kept)
    CHECK(!CutsTerrain(0, 0, -5, 100, 0, -5, SampleGround(flat)));
    CHECK(!CutsTerrain(0, 0, -9, 100, 0, -9, SampleGround(flat)));                    // 1 yd above the floor
    auto wmoWater = [](float, float, float z) { return z; };
    auto dryGap = [](float x, float, float z) { return x > 45.f && x < 55.f ? -10.f : z; };
    CHECK(!CutsTerrain(0, 0, -15, 100, 0, -15, wmoWater));
    CHECK(CutsTerrain(0, 0, -15, 100, 0, -15, dryGap));
    // 2. tolerance = the core's water definition: exactly 2 yd under is still water
    CHECK(!CutsTerrain(0, 0, -12, 100, 0, -12, SampleGround(flat)));
    CHECK(CutsTerrain(0, 0, -12.5f, 100, 0, -12.5f, SampleGround(flat)));

    // 3. sandbank between two valid water points
    auto ridge = [](float x, float) { return (x > 40 && x < 60) ? -2.0f : -20.0f; };
    Result r = Check(0, 0, -10, 100, 0, -10, SampleGround(ridge));
    CHECK(r.cuts);
    CHECK(std::fabs(r.worstDepth - 8.0f) < 0.01f);
    CHECK(r.x > 40 && r.x < 60);
    // the surface route over that sandbank: up, over at level - 1, down
    CHECK(!CutsTerrain(0, 0, -10, 0, 0, -1, SampleGround(ridge)));
    CHECK(!CutsTerrain(0, 0, -1, 100, 0, -1, SampleGround(ridge)));
    CHECK(!CutsTerrain(100, 0, -1, 100, 0, -10, SampleGround(ridge)));

    // 4. the end volume (kEndSkip) is not judged: a spawn just under the floor
    auto shelfEnd = [](float x, float) { return x > 98 ? 0.0f : -20.0f; };
    CHECK(!CutsTerrain(0, 0, -10, 100, 0, -10, SampleGround(shelfEnd)));
    auto shelfStart = [](float x, float) { return x < 2 ? 0.0f : -20.0f; };
    CHECK(!CutsTerrain(0, 0, -10, 100, 0, -10, SampleGround(shelfStart)));

    // 5. short segments are never judged (<= 2 * kEndSkip): the 5 yd dive step stays as it was
    auto wall = [](float, float) { return 100.0f; };
    CHECK(!CutsTerrain(0, 0, 0, 5, 0, 0, SampleGround(wall)));
    CHECK(!CutsTerrain(0, 0, 0, 6, 0, 0, SampleGround(wall)));
    CHECK(CutsTerrain(0, 0, 0, 7, 0, 0, SampleGround(wall)));

    // 6. no terrain data is not a cut
    auto invalid = [](float, float) { return -200000.0f; };
    CHECK(!CutsTerrain(0, 0, -10, 100, 0, -10, SampleGround(invalid)));
    auto nan = [](float, float) { return std::numeric_limits<float>::quiet_NaN(); };
    CHECK(!CutsTerrain(0, 0, -10, 100, 0, -10, SampleGround(nan)));

    // 7. bounded cost: a 5000 yd line takes at most kMaxSamples + 1 samples
    r = Check(0, 0, -5, 5000, 0, -5, SampleGround(flat));
    CHECK(!r.cuts);
    CHECK(r.samples == kMaxSamples + 1);
    r = Check(0, 0, -5, 100, 0, -5, SampleGround(flat));
    CHECK(r.samples == 47 + 1);                                         // ceil((100 - 6) / 2) = 47 steps

    // 8. degenerate input
    CHECK(!CutsTerrain(1, 1, 1, 1, 1, 1, SampleGround(wall)));
    CHECK(!CutsTerrain(0, 0, 0, std::numeric_limits<float>::infinity(), 0, 0, SampleGround(wall)));

    // 9. real Blackstone profile: the straight line runs up to ~9.6 yd under the
    // heightmap (core would have used it: both ends swimmable, no vmap model)
    r = Check(AX, AY, AZ, BX, BY, BZ, SampleGround(ProfileHeight));
    CHECK(r.cuts);
    CHECK(r.worstDepth > 9.0f && r.worstDepth < 10.0f);
    // the surface route at liquid level 0 - 1 stays above that bank (max ground -3.95)
    CHECK(!CutsTerrain(AX, AY, AZ, AX, AY, -1.0f, SampleGround(ProfileHeight)));
    CHECK(!CutsTerrain(AX, AY, -1.0f, BX, BY, -1.0f, SampleGround(ProfileHeight)));
    CHECK(!CutsTerrain(BX, BY, -1.0f, BX, BY, BZ, SampleGround(ProfileHeight)));

    // 10. ocean cliff next to a stuck bot (Evella, -601.3,-6808,-122.1): floor
    // -500 / -225.8 / -13.5 / -12.6 at x -640 / -620 / -601.3 / -580 (y ~ -6800).
    auto cliff = [](float x, float) {
        if (x < -630) return -500.0f;
        if (x < -610) return -225.8f;
        if (x < -590) return -13.5f;
        return -12.6f;
    };
    // a deep swimmer heading east toward the shelf: valid water at both ends? the
    // end at z -12 is water, the start at -122 over the -500 floor is water; the
    // straight line enters the shelf
    CHECK(CutsTerrain(-650, -6800, -122, -560, -6815, -12, SampleGround(cliff)));
    // swimming up first is clear, then along the surface
    CHECK(!CutsTerrain(-650, -6800, -122, -650, -6800, -1, SampleGround(cliff)));
    CHECK(!CutsTerrain(-650, -6800, -1, -560, -6815, -1, SampleGround(cliff)));

    // 11. SWIM_ESCAPE_THROTTLE_20261026 (A): vertical rising escape of a unit
    // that already stands under the heightmap. Real live cases (map 1, heights
    // from data-7272-new/maps): start z, floor, dive target.
    //   Hesterany (-379.3,-6795.8): z -20.7, floor -12.45, target -12.5
    //   Standen   (-135.7,-6966.5): z  -8.7, floor  -2.10, target  -2.1
    //   Brasto    (-558.4,-6911.9): z -14.8, floor  -7.28, target  -7.3
    auto at = [](float g) { return [g](float, float) { return g; }; };
    CHECK(CutsTerrain(-379.3f, -6795.8f, -20.7f, -379.3f, -6795.8f, -12.5f, SampleGround(at(-12.45f))));   // the guard declines it today
    CHECK(IsVerticalEscape(-379.3f, -6795.8f, -20.7f, -379.3f, -6795.8f, -12.5f, at(-12.45f)));
    CHECK(IsVerticalEscape(-135.7f, -6966.5f, -8.7f, -135.7f, -6966.5f, -2.1f, at(-2.10f)));
    CHECK(IsVerticalEscape(-558.4f, -6911.9f, -14.8f, -558.4f, -6911.9f, -7.3f, at(-7.28f)));
    // not sideways: Kateretta (buried 6.5 yd) dives 3 yd sideways to the floor -> still declined
    auto kat = [](float x, float) { return x > -574.5f ? -5.27f : -5.46f; };
    CHECK(!IsVerticalEscape(-573.5f, -6870.4f, -11.8f, -575.2f, -6872.9f, -5.1f, kat));
    CHECK(!IsVerticalEscape(0, 0, -20, 0.3f, 0, -10, at(-10.0f)));        // 0.3 yd sideways: no
    CHECK(IsVerticalEscape(0, 0, -20, 0.2f, 0.1f, -10, at(-10.0f)));      // 0.22 yd: within kVerticalXY
    // not downward, not level
    CHECK(!IsVerticalEscape(0, 0, -20, 0, 0, -25, at(-10.0f)));
    CHECK(!IsVerticalEscape(0, 0, -20, 0, 0, -20, at(-10.0f)));
    // the unit must already be buried (> 2 yd): otherwise the normal rule applies
    CHECK(!IsVerticalEscape(0, 0, -12, 0, 0, -5, at(-10.0f)));            // exactly 2 yd under: not buried
    CHECK(IsVerticalEscape(0, 0, -12.5f, 0, 0, -5, at(-10.0f)));
    // the end must be valid: at most 2 yd under the floor
    CHECK(IsVerticalEscape(0, 0, -20, 0, 0, -12, at(-10.0f)));            // end exactly 2 yd under
    CHECK(!IsVerticalEscape(0, 0, -20, 0, 0, -12.5f, at(-10.0f)));        // end still buried
    // no terrain data: never an escape
    CHECK(!IsVerticalEscape(0, 0, -20, 0, 0, -10, invalid));
    CHECK(!IsVerticalEscape(0, 0, -20, 0, 0, -10, nan));
    CHECK(!IsVerticalEscape(0, 0, std::numeric_limits<float>::quiet_NaN(), 0, 0, -10, at(-10.0f)));
    // a long vertical exit through a deep bank is the same rule (Evella-type depth)
    CHECK(IsVerticalEscape(-601.3f, -6808, -122.1f, -601.3f, -6808, -13.5f, cliff));

    std::printf("%s (%d failure(s))\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
