// NAV_ISLAND_STEP_20261123: near connected navmesh step for proven islands (NavUnstuck.h).
// g++ -std=c++17 -I src tests/NavIslandStepTest.cpp -o nav-island-step-test && ./nav-island-step-test
#include "playerbot/NavUnstuck.h"
#include <cmath>
#include <cstdio>
#include <vector>

using namespace NavUnstuck;
static int checks = 0, fails = 0;
static void expect(bool c, char const* n) { ++checks; if (!c) { ++fails; std::printf("FAIL %s\n", n); } }

struct Cand { float d, dz; bool connected; };
// Mirror of the ChooseDestination loop: candidates sorted by 2D distance,
// at most NEAR_STEP_MAX_CHECKED probed, first accepted wins (-1: none, node search follows).
static int Pick(std::vector<Cand> const& c, unsigned& probes)
{
    probes = 0;
    for (size_t i = 0; i < c.size(); ++i)
    {
        if (probes >= NEAR_STEP_MAX_CHECKED) break;
        ++probes;
        if (NearStepAccepted(c[i].d, c[i].dz, c[i].connected)) return int(i);
    }
    return -1;
}

int main()
{
    expect(NEAR_STEP_MAX_XY == 3.0f && NEAR_STEP_MAX_DZ == 3.0f, "bounds equal the node snap bounds");
    expect(NEAR_STEP_MAX_CHECKED == 12, "probe cap");
    expect(NEAR_STEP_MAX_DROP == 6.0f, "drop bound (NAV_ISLAND_DROP_20261123)");
    expect(NearStepAccepted(1.22f, -0.73f, true), "ground 1.2 yd beside a sliver");
    expect(!NearStepAccepted(0.28f, -0.30f, false), "island neighbour refused");
    expect(!NearStepAccepted(0.f, 0.f, false), "own island polygon refused");
    expect(NearStepAccepted(3.0f, 3.0f, true) && NearStepAccepted(3.0f, -6.0f, true), "inclusive bounds");
    expect(!NearStepAccepted(3.01f, 0.f, true), "too far");
    expect(!NearStepAccepted(0.3f, 3.95f, true), "step up stays limited to 3 yd");
    expect(NearStepAccepted(0.9f, -3.4f, true), "cart top edge 3.4 yd down now accepted");
    // NAV_ISLAND_DROP_20261123: live 2026-11-23, raised island at the Barrens
    // ground next to it 3.0-4.5 yd lower (offline Detour, production mmaps).
    expect(NearStepAccepted(0.57f, -3.77f, true) && NearStepAccepted(0.23f, -4.52f, true) && NearStepAccepted(0.f, -4.17f, true), "raised island drops");
    expect(!NearStepAccepted(0.5f, -6.01f, true) && !NearStepAccepted(0.5f, -20.f, true), "no deeper drop (roof)");
    expect(!NearStepAccepted(0.5f, std::nanf(""), true), "NaN dz refused");
    // NAV_UNSTUCK_THROUGHPUT_20261123
    expect(RescueSlotSpent(true) && !RescueSlotSpent(false), "only a found destination spends a rescue slot");
    expect(!NearStepAccepted(std::nanf(""), 0.f, true), "NaN distance refused");

    unsigned probes = 0;
    // Offline order at a sliver vertex: 6 island polygons, then the ground.
    std::vector<Cand> sliver = { {0,0,false},{0.27f,0.3f,false},{0.3f,0,false},{0.5f,0.4f,false},{0.8f,-0.6f,false},{1.0f,0.5f,false},{1.22f,-0.73f,true},{1.5f,-0.5f,true} };
    expect(Pick(sliver, probes) == 6 && probes == 7, "sliver: first connected ground within cap");
    // Cart top edge: connected but 3.4 yd below, the next one fits.
    std::vector<Cand> top = { {0,-6.4f,true},{0.4f,0,false},{0.6f,0.2f,false},{0.87f,-2.81f,true} };
    expect(Pick(top, probes) == 3, "too deep first, then a fitting edge");
    // offline order at (-12.5,-3648.0,31.7): 8 own-island polygons, ground 3.77 yd down 9th
    std::vector<Cand> raised(8, Cand{0.3f, -0.2f, false});
    raised.push_back(Cand{0.76f, -3.77f, true});
    expect(Pick(raised, probes) == 8 && probes == 9, "ninth candidate within the cap of 12");
    // Nothing fits: no step, falls through to the existing node search.
    std::vector<Cand> none(20, Cand{0.5f, 0.f, false});
    expect(Pick(none, probes) == -1 && probes == NEAR_STEP_MAX_CHECKED, "bounded probes, no candidate");
    expect(Pick({}, probes) == -1 && probes == 0, "empty query");

    std::printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
