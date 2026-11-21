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

    // TRAVEL_COOLDOWN_STUCK_FIX_20261121: spent move retries expire the trip.
    CHECK(ai::RouteFailureShouldExpire(true));
    CHECK(!ai::RouteFailureShouldExpire(false));

    // Spent-retry COOLDOWN while the destination is still active must expire.
    CHECK(ai::SpentRetryActiveCooldownNeedsExpire(true, true, true));
    CHECK(!ai::SpentRetryActiveCooldownNeedsExpire(true, true, false));  // still retrying
    CHECK(!ai::SpentRetryActiveCooldownNeedsExpire(true, false, true)); // destination inactive: normal cooldown
    CHECK(!ai::SpentRetryActiveCooldownNeedsExpire(false, true, true)); // not COOLDOWN
    CHECK(!ai::SpentRetryActiveCooldownNeedsExpire(false, false, false));

    std::cout << "Travel move priority and collapsed-path policy passed\n";
}
