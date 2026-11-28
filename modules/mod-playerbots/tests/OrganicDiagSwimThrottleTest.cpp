// SWIM_ESCAPE_THROTTLE_20261026 (B): SWIM_TERRAIN diagnostics throttle per
// bot and call site (at=), with a longer interval than the other kinds.
// g++ -std=c++17 -I modules/mod-playerbots/src/playerbot modules/mod-playerbots/tests/OrganicDiagSwimThrottleTest.cpp -o /tmp/odt && /tmp/odt
#include "OrganicQuestDiag.h"
#include <cstdio>

using namespace ai::organic_diag;

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

int main()
{
    // stable, distinct, 28-bit subjects per call-site tag
    char const* tags[] = { "core", "water_to_land", "swim_route", "dive", "dive_escape" };
    for (char const* a : tags)
    {
        CHECK(SubjectFromTag(a) == SubjectFromTag(a));
        CHECK((SubjectFromTag(a) & ~0x0FFFFFFFu) == 0);
        for (char const* b : tags)
            if (a != b)
                CHECK(SubjectFromTag(a) != SubjectFromTag(b));
    }
    CHECK(SubjectFromTag(nullptr) == SubjectFromTag(""));

    // interval: 60 s for SWIM_TERRAIN, others unchanged (10 s)
    CHECK(IntervalFor(Kind::SwimTerrain) == 60000u);
    CHECK(IntervalFor(Kind::NoRoute) == kIntervalMs);
    CHECK(IntervalFor(Kind::Drop) == kIntervalMs);
    CHECK(IntervalFor(Kind::Objective) == kIntervalMs);

    // one bot, one at=, many destinations: one line per minute
    Throttle t;
    std::uint64_t const k = Key(42, Kind::SwimTerrain, SubjectFromTag("water_to_land"));
    std::uint32_t const iv = IntervalFor(Kind::SwimTerrain);
    CHECK(t.Allow(k, 1000, iv));
    CHECK(!t.Allow(k, 1000 + 10000, iv));                     // the old 10 s would have let this through
    CHECK(!t.Allow(k, 1000 + 59999, iv));
    CHECK(t.Allow(k, 1000 + 60000, iv));
    // other at= of the same bot is its own key
    CHECK(t.Allow(Key(42, Kind::SwimTerrain, SubjectFromTag("dive")), 1000 + 60001, iv));
    CHECK(t.Allow(Key(42, Kind::SwimTerrain, SubjectFromTag("dive_escape")), 1000 + 60002, iv));
    // other bot is its own key
    CHECK(t.Allow(Key(43, Kind::SwimTerrain, SubjectFromTag("water_to_land")), 1000 + 60003, iv));
    // NO_ROUTE keeps 10 s
    std::uint64_t const n = Key(42, Kind::NoRoute, 7);
    CHECK(t.Allow(n, 0, IntervalFor(Kind::NoRoute)));
    CHECK(t.Allow(n, 10000, IntervalFor(Kind::NoRoute)));
    // wraparound of the ms timer
    std::uint64_t const w = Key(44, Kind::SwimTerrain, SubjectFromTag("core"));
    CHECK(t.Allow(w, 0xFFFFFF00u, iv));
    CHECK(!t.Allow(w, 0x00000100u, iv));

    std::printf("%s (%d failure(s))\n", failures ? "FAILED" : "ALL PASS", failures);
    return failures ? 1 : 0;
}
