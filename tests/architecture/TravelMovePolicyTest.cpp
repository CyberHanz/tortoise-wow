#include "../../modules/mod-playerbots/src/playerbot/TravelMovePolicy.h"

#include <cstdlib>
#include <iostream>
#include <string>

#define CHECK(x) do { if (!(x)) { std::cerr << "line " << __LINE__ << ": " #x << '\n'; std::exit(1); } } while (0)

int main()
{
    // Above grind/RPG at 5, below food at 6 and loot at 6.5.
    CHECK(ai::TravelMoveRelevance > 5.0f);
    CHECK(ai::TravelMoveRelevance < 6.0f);
    CHECK(ai::TravelMountCheckRelevance > ai::TravelMoveRelevance);
    CHECK(ai::TravelMountCheckRelevance < 6.0f);

    float const arrival = 0.1f;
    CHECK(ai::CollapsedTravelPathIsNotProgress(0.0f, 269.7f, arrival));
    CHECK(ai::CollapsedTravelPathIsNotProgress(0.05f, 40.0f, arrival));
    CHECK(!ai::CollapsedTravelPathIsNotProgress(12.0f, 269.7f, arrival));
    CHECK(!ai::CollapsedTravelPathIsNotProgress(0.05f, 0.05f, arrival));
    CHECK(!ai::CollapsedTravelPathIsNotProgress(0.0f, 0.0f, arrival));

    CHECK(std::string(ai::TravelingStatusText(true, false)) == "false (expected while READY)");
    CHECK(std::string(ai::TravelingStatusText(false, false)) == "FALSE!");
    CHECK(std::string(ai::TravelingStatusText(true, true)) == "true");
    CHECK(std::string(ai::TravelingStatusText(false, true)) == "true");

    // TRAVEL_COOLDOWN_STUCK_FIX_20261121: expire only when retries spent AND
    // failure was recorded in recovery memory.
    CHECK(ai::RouteFailureShouldExpire(true, true));
    CHECK(!ai::RouteFailureShouldExpire(true, false));  // keep COOLDOWN throttle
    CHECK(!ai::RouteFailureShouldExpire(false, true));  // still retrying
    CHECK(!ai::RouteFailureShouldExpire(false, false));

    std::cout << "Travel move priority and collapsed-path policy passed\n";
}
