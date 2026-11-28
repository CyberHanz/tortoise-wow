// SPARKWATER_WALK_N3B_20261025: pure rules of the gossip flight endpoint
// diagnostics (GossipTaxiRoutes.h). Numbers are TEST DATA (Sparkwater Port
// taxi node 117 at z 19.91, navmesh z 5.86); the code has no ids.
// g++ -std=c++17 -I modules/mod-playerbots/src modules/mod-playerbots/tests/SparkwaterWalkN3BTest.cpp
#include "playerbot/GossipTaxiRoutes.h"
#include <cmath>
#include <cstdio>
#include <cstring>

static int failures = 0;
#define CHECK(c) do { if (c) std::printf("PASS %s\n", #c); else { ++failures; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

using namespace ai::gossip_taxi;

static bool has(char const* s, char const* part) { return s && std::strstr(s, part) != nullptr; }

int main()
{
    // Endpoint walk access
    CHECK(EndpointWalkProblem(false, 1, 1) == nullptr);                       // stored node with links both ways
    CHECK(EndpointWalkProblem(false, 3, 3) == nullptr);                       // Gazzik-like: 3 out / 3 in
    CHECK(has(EndpointWalkProblem(true, 0, 0), "runtime node"));              // the startup case before N3B
    CHECK(has(EndpointWalkProblem(true, 0, 0), "(organic walk)"));            // says what to add
    CHECK(has(EndpointWalkProblem(false, 0, 0), "dead end"));
    CHECK(has(EndpointWalkProblem(false, 0, 2), "cannot leave"));
    CHECK(has(EndpointWalkProblem(false, 2, 0), "cannot walk to"));
    CHECK(EndpointWalkProblem(true, 1, 1) == nullptr);                        // links present: fine whatever made it

    // Flight link reasons, in order of the checks
    CHECK(FlightLinkProblem(true, true, false, true, true, true) == nullptr);
    CHECK(has(FlightLinkProblem(false, true, false, false, false, false), "source taxi node"));
    CHECK(has(FlightLinkProblem(true, false, false, false, false, false), "destination taxi node"));
    CHECK(has(FlightLinkProblem(true, true, true, false, false, false), "same travel node"));
    CHECK(has(FlightLinkProblem(true, true, false, false, false, false), "no link"));
    CHECK(has(FlightLinkProblem(true, true, false, true, false, false), "not a flight path"));
    CHECK(has(FlightLinkProblem(true, true, false, true, true, false), "another TaxiPath"));

    // The stored Sparkwater node (DBC x/y, navmesh z) still matches its taxi node
    {
        float const dz = 19.91f - 5.86f;
        CHECK(std::fabs(dz) < NODE_MATCH_RANGE);
        CHECK(NODE_MATCH_RANGE - std::fabs(dz) > 0.5f);                       // margin
        CHECK(DIAG_NEAREST_RANGE >= NODE_MATCH_RANGE);
        // The runtime fallback still snaps a node in the air (kept from N3).
        CHECK(SnapNodeZ(19.91f, 5.73f, INVALID_SURFACE * 2) == 5.73f);
    }

    std::printf(failures ? "%d failures\n" : "all passed\n", failures);
    return failures ? 1 : 0;
}
